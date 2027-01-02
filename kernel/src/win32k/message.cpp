// Messages: sending, thread queues, input and activation, timers, GetMessage.
#include <algorithm>
#include <cstring>
#include <optional>

#include "narrow.hpp"
#include "../boot.hpp"
#include "../log.hpp"
#include "../nls.hpp"
#include "../syscall.hpp"
#include "../vm.hpp"
#include "backdrop.hpp"
#include "gpu.hpp"
#include "window.hpp"

namespace pn::win32k {

// XamlHost opts its dispatcher into WM_POINTER. A mouse has one pointer,
// one current sample and no touch/pen history. Keep its screen coordinates
// with the delivered message even if the mouse has moved since then.
static thread_local bool pointer_for_thread;
static std::atomic<int> pointer_for_all{-1};  // or what the program has decided, once for all of its threads
static bool pointers_on() { return pointer_for_thread || pointer_for_all == 1; }
static thread_local Msg pointer_message;
static thread_local u32 pointer_frame;
static thread_local bool pointer_known;      // a program can ask for it: no message of another kind has come since
static thread_local bool pointer_promoted;  // what it went down with has become a message of the mouse: it is not the primary one until it is up
static thread_local bool pointer_left;      // DefWindowProc got the last one
static thread_local u64 pointer_holds;       // the window that it went down in has it until it is up
// The hooks do not hear of these.
static bool of_pointer(const Msg& m) { return m.message >= 0x241 && m.message <= 0x24F; }
// Which message of a pointer that of the mouse is: it goes down with the first button and up with the last one.
static void forget_pointer_sample() { pointer_known = false; }
static u32 mouse_id(const Msg& m) { return m.message < 0x200 ? m.message - 0xA0 + 0x200 : m.message; }  // as if all were in the client area
static bool twice(const Msg& m) { const u32 id = mouse_id(m); return id == 0x203 || id == 0x206 || id == 0x209 || id == 0x20D; }  // WM_LBUTTONDBLCLK and the others
static u32 pointer_id(const Msg& m) {
    const u32 held = m.keys & 0x73;
    switch (mouse_id(m)) {
    case 0x201: case 0x203: case 0x204: case 0x206: case 0x207: case 0x209: case 0x20B: case 0x20D: return held & (held - 1) ? 0x245 : 0x246;
    case 0x202: case 0x205: case 0x208: case 0x20C: return held ? 0x245 : 0x247;
    case 0x20A: return 0x24E;
    case 0x20E: return 0x24F;
    default: return 0x245;
    }
}
static u32 pointer_flags(const Msg& m) {
    static constexpr u32 kButtons[][2] = {{1, 0x10}, {2, 0x20}, {0x10, 0x40}, {0x20, 0x80}, {0x40, 0x100}};
    u32 flags = (pointer_promoted ? 2 : 0x2002) | (m.sink.hwnd ? 0x400000 /*POINTER_FLAG_HASTRANSFORM*/ : 0);
    for (auto& [key, flag] : kButtons)
        if (m.keys & key) flags |= flag | 4;
    switch (pointer_id(m)) {
    case 0x246: return flags | 0x10000;
    case 0x247: return flags | 0x40000;
    case 0x24E: return flags | 0x80000;
    case 0x24F: return flags | 0x100000;
    default: return flags | 0x20000;
    }
}
static u32 pointer_change(const Msg& m) {  // POINTER_BUTTON_CHANGE_TYPE
    switch (mouse_id(m)) {
    case 0x201: case 0x203: return 1;
    case 0x202: return 2;
    case 0x204: case 0x206: return 3;
    case 0x205: return 4;
    case 0x207: case 0x209: return 5;
    case 0x208: return 6;
    case 0x20B: case 0x20D: return m.wParam >> 16 == 1 ? 7 : 9;
    case 0x20C: return m.wParam >> 16 == 1 ? 8 : 10;
    default: return 0;
    }
}
static i32 himetric_of(i32 pixels) { return pixels * 2540 / 96; }  // how large the screen is, in hundredths of a millimeter
NTSYS(NtUserGetPointerDeviceRects) {  // (device, its rectangle in those, the one on the screen)
    auto& vm = AddressSpace::get();
    if ((c.arg(0) != ~0ull && c.arg(0) != kTouchDevice) || !vm.writable(c.arg(1), sizeof(Rect)) || !vm.writable(c.arg(2), sizeof(Rect))) return 0;
    *gp<Rect>(c.arg(1)) = {0,0,himetric_of(screen_w()),himetric_of(screen_h())};
    *gp<Rect>(c.arg(2)) = {0,0,screen_w(),screen_h()};
    return 1;
}
NTSYS(NtUserGetPointerInfoList) {
    if (c.arg32(0) != 1) return touch_info(c);  // a finger
    auto& vm = AddressSpace::get();
    auto fail = [&](u32 error) -> u64 { set_last_error(c, error); return 0; };
    Window* consumer = pointer_known ? window(pointer_message.hwnd) : nullptr;
    if (!consumer || consumer->hwnd != pointer_message.hwnd || consumer->dead || consumer->destroying ||
        consumer->pid != current_pid() || consumer->tid != w32(c).tid ||
        c.arg32(0) != 1 || c.arg32(1) != 1 || c.arg32(4) != 96) return fail(87);
    if (!vm.readable(c.arg(5), sizeof(u32)) || !vm.readable(c.arg(6), sizeof(u32)) ||
        !vm.writable(c.arg(5), sizeof(u32)) || !vm.writable(c.arg(6), sizeof(u32))) return fail(998);
    // The native win32u entry takes the 96-byte layout. A differently sized
    // caller was rejected above; never infer its pointer width from the process.
    const Msg& m = pointer_message;
    struct Info {
        u32 type,id,frame,flags;
        u64 device,hwnd;
        i32 x,y,hx,hy,rx,ry,rhx,rhy;
        u32 time,count,data,keys;
        u64 counter;
        u32 change,pad;
    };
    static_assert(sizeof(Info) == 96);
    bool space = *gp<u32>(c.arg(5)) && *gp<u32>(c.arg(6));
    if (c.arg(7) && !space) return fail(122);
    if (c.arg(7) && !vm.writable(c.arg(7), sizeof(Info))) return fail(998);
    *gp<u32>(c.arg(5)) = *gp<u32>(c.arg(6)) = 1;
    if (!c.arg(7)) return 1;
    auto himetric = [](i32 v, i32 all) { return i32(std::lround(double(v) * himetric_of(all) / all)); };
    const i32 hx = himetric(m.x, screen_w()), hy = himetric(m.y, screen_h());
    const Info sample{4,1,pointer_frame,pointer_flags(m),
        ~0ull,m.hwnd,m.x,m.y,hx,hy,m.x,m.y,hx,hy,m.time,1,m.message == 0x20A || m.message == 0x20E ? u32(i32(i16(m.wParam >> 16))) : 0,
        m.keys,m.pointer_counter,pointer_change(m),0};
    std::memcpy(gp<void>(c.arg(7)), &sample, sizeof(sample));
    return 1;
}
// NtUserGetPointerInputTransform(id, how many, 4x4 matrices out): from where an input sink is to the screen. Only its input has one.
NTSYS(NtUserGetPointerInputTransform) {
    if (!pointer_message.hwnd || c.arg32(0) != 1 || c.arg32(1) != 1 || !AddressSpace::get().writable(c.arg(2), 64)) return set_last_error(c, 87), 0;
    if (!pointer_message.sink.hwnd) return set_last_error(c, 232 /*ERROR_NO_DATA*/), 0;
    const float* m = pointer_message.sink.to_screen;
    const float all[16] = {m[0], m[1], 0, m[2], m[3], m[4], 0, m[5], 0, 0, 1, 0, m[6], m[7], 0, m[8]};
    std::memcpy(gp<void>(c.arg(2)), all, sizeof all);
    return 1;
}
bool mouse_is_pointer() { return pointer_message.hwnd; }
// Whether what was told of a pointer comes as a message of the mouse, too. While a button is down, going down has decided that.
static bool as_mouse_too(const Msg& m) {
    const u32 id = pointer_id(m);
    return id == 0x245 && (m.keys & 0x73) ? pointer_promoted : pointer_left || (id == 0x247 && pointer_promoted);
}
void pointer_unhandled(Call& c) {
    if (!pointer_message.hwnd || pointer_left) return;
    pointer_left = true;
    if (pointer_id(pointer_message) == 0x246) pointer_promoted = true, input_state().pointed_flags &= ~0x2000u;
    if (Queue* q = find_queue(w32(c).tid)) q->notify(pointer_id(pointer_message) == 0x245 ? 0x2 : 0x4);
}
NTSYS(NtUserEnableMouseInPointerForThread) {  // takes nothing: it is for good
    pointer_for_thread = true;
    return 1;
}
NTSYS(NtUserEnableMouseInPointer) {  // (BOOL)
    int before = -1;
    const int on = static_cast<int>(c.arg32(0));
    if (on != 0 && on != 1) return set_last_error(c, 87), 0;
    if (!pointer_for_all.compare_exchange_strong(before, on) && before != on) return set_last_error(c, 5), 0;
    return 1;
}
NTSYS(NtUserIsMouseInPointerEnabled) { return pointer_for_all == 1; }  // not for a thread

namespace {

constexpr u32 WM_QUIT = 0x12, WM_PAINT = 0x0F, WM_TIMER = 0x113, WM_SYSTIMER = 0x118;
constexpr u32 QS_INPUT = 0x7, QS_POSTMESSAGE = 0x8, QS_TIMER = 0x10, QS_PAINT = 0x20, QS_SENDMESSAGE = 0x40,
              QS_ALLPOSTMESSAGE = 0x100, QS_RAWINPUT = 0x400;

// CLIENTTHREADINFO, which user32 reads for GetFocus, GetActiveWindow, GetInputState.
namespace cti {
constexpr u64 fsWakeBits = 0x04;
constexpr u64 cPumpHooks = 0x1c;  // i32: how many message pump hooks the thread has
constexpr u64 hwndFocus = 0x20;
constexpr u64 hwndActive = 0x28;
constexpr u64 Size = 0x40;
}  // namespace cti

struct Queues {
    smap<u32, Queue*> by_tid;
    u64 next_timer = 0x7FFF;
};
Queues& queues() { return shared_state<Queues>(SLOT_QUEUES); }

u64 g_pfn_w = 0, g_pfn_a = 0;  // in this process

bool under(u64 hwnd, u64 root) {
    for (Window* p = window(hwnd); p; p = p->parent())
        if (p->hwnd == root) return true;
    return false;
}

bool filter_ok(const Msg& m, u64 hwnd, u32 lo, u32 hi) {
    if (static_cast<i32>(hwnd) == -1) {  // messages of no window
        if (m.hwnd) return false;
    } else if (hwnd && m.hwnd != hwnd && !under(m.hwnd, hwnd)) {
        return false;
    }
    if (lo == 0 && hi == 0) return true;
    return m.message >= lo && m.message <= hi;
}

bool in_range(u32 lo, u32 hi, u32 a, u32 b) { return (lo == 0 && hi == 0) || (lo <= b && hi >= a); }

}  // namespace

void write_msg(u64 p, const Msg& m) {
    *gp<u64>(p + 0x00) = m.hwnd;
    *gp<u32>(p + 0x08) = m.message;
    *gp<u32>(p + 0x0c) = 0;
    *gp<u64>(p + 0x10) = m.wParam;
    *gp<u64>(p + 0x18) = m.lParam;
    *gp<u32>(p + 0x20) = m.time;
    *gp<i32>(p + 0x24) = m.x;
    *gp<i32>(p + 0x28) = m.y;
    *gp<u32>(p + 0x2c) = 0;
}

namespace {

u32 self(Call& c) { return static_cast<u32>(c.th->tid); }

// When a timer of a window that is set now runs out. Windows counts ticks of its clock for these, also when the program has asked for a finer
// one: the next tick, and one more for each that fits into the time.
u64 timer_due(u32 elapse) {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    const u64 whole = u64{elapse} * 10000 / kTick100ns * kTick100ns;
    // A little more than now, as on_tick still takes a tick that has just been for the next one.
    const auto at = on_tick(now + nanoseconds(whole * 100 + 250'001), Clocked::Ticks);
    return now_ms() + static_cast<u64>(ceil<milliseconds>(at - now).count());
}

// What is in the queue now, as QS_* bits.
u32 queue_bits(Queue& q) {
    u32 b = 0;
    if (!q.posted.empty() || q.quit) b |= QS_POSTMESSAGE | QS_ALLPOSTMESSAGE;
    if (!q.input.empty()) b |= QS_INPUT | QS_RAWINPUT;
    // A scheduled dispatch notification wakes the thread without putting a posted message in its queue.
    if (!q.sent.empty() || !q.ll_keys.empty() || !q.ll_mice.empty() || !q.idle.empty()) b |= QS_SENDMESSAGE;
    if (q.paint_pending) b |= QS_PAINT;
    u64 t = now_ms();
    for (auto& tm : q.timers)
        if (tm.due <= t) b |= QS_TIMER;
    if ((q.track_flags & 1) && t >= q.hover_due) b |= QS_TIMER;
    return b;
}

// Of queue_bits, what came since the program last looked. A timer that ran out before that and was
// left in the queue is not new: a wait that ended for it again and again would spin.
u32 fresh_bits(Queue& q) {
    u32 b = queue_bits(q) & q.wake & ~QS_TIMER;
    const u64 t = now_ms();
    for (auto& tm : q.timers)
        if (tm.due <= t && tm.due > q.timers_seen) b |= QS_TIMER;
    if ((q.track_flags & 1) && t >= q.hover_due) b |= QS_TIMER;
    return b;
}
void looked_at(Queue& q, u32 bits) {
    q.wake &= ~bits;
    if (bits & QS_TIMER) q.timers_seen = now_ms();
}

}  // namespace

Queue* find_queue(u32 tid) {
    auto& m = queues().by_tid;
    auto it = m.find(tid);
    return it == m.end() ? nullptr : it->second;
}

Queue& queue_of(u32 tid) {
    Queue*& q = queues().by_tid[tid];
    if (!q) {
        q = shm_new<Queue>();
        q->tid = tid;
        q->looked = now_ms();
        q->pid = tid == static_cast<u32>(t_self ? t_self->tid : 0) ? current_pid() : 0;
    }
    return *q;
}

void set_process_layout(u32 pid, u32 klid) {
    for (auto& [tid, q] : queues().by_tid)
        if (q->pid == pid && q->layout != klid) {
            q->layout = klid;
            q->accent = 0;
        }
}

bool layout_in_use(u32 klid) {
    for (auto& [tid, q] : queues().by_tid)
        if (q->layout == klid) return true;
    return false;
}

std::vector<u32> gui_processes() {
    std::vector<u32> out;
    for (auto& [tid, q] : queues().by_tid)
        if (q->pid && std::find(out.begin(), out.end(), q->pid) == out.end()) out.push_back(q->pid);
    return out;
}

void process_gone(u32 pid) {
    gpu_stats_process_gone(pid);
    if (!session_has(SLOT_QUEUES)) return;
    UserGuard g;
    std::vector<u32> threads;
    for (auto& [tid, q] : queues().by_tid)
        if (q->pid == pid) threads.push_back(tid);
    for (u32 t : threads) thread_gone(t);
    raw_gone(pid);
    classes_gone(pid);
    clipboard_gone(pid);
    menus_gone(pid);
    cursors_gone(pid);
    accels_gone(pid);
    proc_handles_gone(pid);
    mode_gone(pid);
}

// Programs read the foreground window from shared memory.
static void publish_foreground() {
    Queue* q = find_queue(input_state().foreground);
    *gp<u64>(server_info() + srv::ForegroundWindow) = q ? q->active : 0;
}

void queue_gone(u32 tid) {
    Queue* q = find_queue(tid);
    if (!q) return;
    auto answer = [](Sent* s) {
        if (s->orphan || s->kind != Sent::Send) {
            heap_free(s->text);
            shm_delete(s);
            return;
        }
        s->done = true;
        if (Queue* f = find_queue(s->from)) f->ev.notify_all();
    };
    for (Sent* s : q->sent) answer(s);
    for (Sent* s : q->handling) answer(s);
    // What it sent elsewhere has nobody to return to.
    for (auto& [t, o] : queues().by_tid) {
        for (Sent* s : o->sent) if (s->from == tid) s->orphan = true;
        for (Sent* s : o->handling) if (s->from == tid) s->orphan = true;
    }
    Input& in = input_state();
    const bool front = in.foreground == tid;
    if (front) in.foreground = 0;
    if (q->cti) heap_free(q->cti);
    queues().by_tid.erase(tid);
    shm_delete(q);
    if (front) publish_foreground();
}

void Queue::notify(u32 bits) {
    wake |= bits;
    if (cti) *gp<u32>(cti + cti::fsWakeBits) |= bits;
    ev.notify_all();
}

// The thread's CLIENTTHREADINFO: focus and active window as user32 sees them.
static void sync_cti(Call& c, Queue& q) {
    if (!c.th) return;
    u64 cinfo = c.th->teb + ci::Teb;
    if (!q.cti) q.cti = heap_alloc(cti::Size);
    *gp<u64>(cinfo + 0x60) = q.cti;
    *gp<u64>(q.cti + cti::hwndFocus) = q.focus;
    *gp<u64>(q.cti + cti::hwndActive) = q.active;
    *gp<u32>(q.cti + cti::fsWakeBits) = queue_bits(q) | (q.timers.empty() ? 0 : QS_TIMER);
}

// The table of the 32-bit ntdll, which has as wide entries: where DefWindowProc is the second, the fifth and the sixth.
static u64 table32(const char* def) {
    const u32 proc = static_cast<u32>(pe_export(g_ntdll32, def));
    const u64 end = g_ntdll32 + 0x4000;
    for (u64 at = g_ntdll32 + 0x1000; proc && at < end; at += 8)
        if (*gp<u64>(at) == proc && *gp<u64>(at + 0x18) == proc && *gp<u64>(at + 0x20) == proc) return at - 8;
    logf("[win32k] %s is in no table", def);
    return 0;
}

void find_narrow_procedures() {
    g_pfn_a = table32("NtdllDefWindowProc_A"), g_pfn_w = table32("NtdllDefWindowProc_W");
    if (!g_pfn_a || !g_pfn_w) return;
    // The same addresses: the 32-bit ntdll.dll is at the same place in every process, and nobody else reads these.
    const u64 psi = server_info();
    // What user32 finds in these it takes for both kinds of program, and does not ask for the other's: on Windows that is so for DefWindowProc alone.
    for (u32 i : {1, 4, 5}) {
        *gp<u64>(psi + srv::apfnClientA + 8 * i) = *gp<u64>(g_pfn_a + 8 * i);
        *gp<u64>(psi + srv::apfnClientW + 8 * i) = *gp<u64>(g_pfn_w + 8 * i);
    }
    std::memcpy(gp<void>(psi + srv::apfnClientWorker), gp<void>(g_pfn_w + 24 * 8), 11 * 8);
    std::memcpy(gp<void>(psi + srv::apfnClientNtdll), gp<void>(g_pfn_w + 24 * 8), 18 * 8);
}

u64 client_pfn(Call& c, int index, bool ansi) {
    if (!g_pfn_w) {
        u64 ntdll = g_ntdll.base;
        u64 fn = pe_export(ntdll, "RtlRetrieveNtUserPfn");
        u64 out = heap_alloc(0x18);
        NTSTATUS s = static_cast<NTSTATUS>(guest_call(c, fn, {out, out + 8, out + 0x10}));
        if (nt_success(s)) {
            g_pfn_a = *gp<u64>(out);
            g_pfn_w = *gp<u64>(out + 8);
            if (g_verbose >= 1) {
                std::string line;
                // Through ntdll's forwarding stubs (adrp/add/br, then adrp/ldr/br) to the target.
                auto follow = [](u64 a) {
                    for (int hop = 0; hop < 3; ++hop) {
                        u32 i0 = *gp<u32>(a), i1 = *gp<u32>(a + 4);
                        if ((i0 & 0x9F000000) != 0x90000000) break;
                        i64 imm = (i64(i0 >> 29 & 3) | (i64(i0 >> 5 & 0x7FFFF) << 2)) << 12;
                        imm = (imm << 31) >> 31;
                        u64 page = (a & ~0xFFFull) + static_cast<u64>(imm);
                        if ((i1 & 0xFFC00000) == 0x91000000) a = page + (i1 >> 10 & 0xFFF);
                        else if ((i1 & 0xFFC00000) == 0xF9400000) a = *gp<u64>(page + ((i1 >> 10 & 0xFFF) << 3));
                        else break;
                    }
                    return a;
                };
                for (int i = 0; i < 24; ++i) {
                    char b[40];
                    std::snprintf(b, sizeof b, " %d:%llx", i, (unsigned long long)follow(*gp<u64>(g_pfn_w + 8 * i)));
                    line += b;
                }
                logf("[win32k] client procedures (W):%s", line.c_str());
            }
        } else {
            PN_INFO("[win32k] RtlRetrieveNtUserPfn failed (0x%x)", s);
        }
        heap_free(out);
    }
    u64 t = ansi ? g_pfn_a : g_pfn_w;
    return t ? *gp<u64>(t + 8 * u64(index)) : 0;
}

// ---- sending ------------------------------------------------------------------------------

static u64 call_window(Call& c, Window* w, u32 msg, u64 wp, u64 lp);

// Runs a window's procedure on the calling thread, which owns it.
static u64 call_proc(Call& c, Window* w, u32 msg, u64 wp, u64 lp) {
    if (w->dead) return 0;
    const u64 hwnd = w->hwnd;
    if (hooked(c, WH_CALLWNDPROC)) {
        call_message_hooks(c, WH_CALLWNDPROC, w, msg, wp, lp);
        if (!window(hwnd)) return 0;
    }
    u64 r = call_window(c, w, msg, wp, lp);
    if (hooked(c, WH_CALLWNDPROCRET) && window(hwnd)) call_message_hooks(c, WH_CALLWNDPROCRET, w, msg, wp, lp, r);
    return r;
}

static u64 call_window(Call& c, Window* w, u32 msg, u64 wp, u64 lp) {
    if (w->server_proc || (w->f<u8>(wnd::state + 2) & 4)) return def_window_proc(c, w, msg, wp, lp);
    u64 proc = w->f<u64>(wnd::lpfnWndProc);
    if (!proc) return 0;
    return call_client_proc(c, w, proc, (w->f<u8>(wnd::state + 2) & 8) != 0, msg, wp, lp);
}

u64 call_client_proc(Call& c, Window* w, u64 proc, bool ansi, u32 msg, u64 wp, u64 lp) {
    u64 pfn = client_pfn(c, PFN_DispatchMessage, ansi);
    const Narrow narrow(msg, wp, lp);
    struct {
        u64 pwnd;
        u32 msg, pad;
        u64 wParam, lParam, xParam, xpfnProc;
    } in{w ? w->pwnd : 0, msg, 0, wp, lp, proc, pfn};
    u64 cinfo = c.th->teb + ci::Teb;
    u64 saved_h = *gp<u64>(cinfo + ci::CallbackWnd), saved_p = *gp<u64>(cinfo + ci::CallbackWnd + 8), saved_c = *gp<u64>(cinfo + ci::CallbackWnd + 16);
    *gp<u64>(cinfo + ci::CallbackWnd) = w ? w->hwnd : 0;
    *gp<u64>(cinfo + ci::CallbackWnd + 8) = in.pwnd;
    *gp<u64>(cinfo + ci::CallbackWnd + 16) = w ? w->f<u64>(wnd::actctx) : 0;
    std::vector<u8> out;
    NTSTATUS s = user_callback(c, msg == 0x240 ? CB_fnTOUCH : CB_fnDWORD, &in, sizeof(in), &out);
    *gp<u64>(cinfo + ci::CallbackWnd) = saved_h;
    *gp<u64>(cinfo + ci::CallbackWnd + 8) = saved_p;
    *gp<u64>(cinfo + ci::CallbackWnd + 16) = saved_c;
    if (!nt_success(s)) PN_INFO("[win32k] message %x: callback failed (0x%x)", msg, s);
    u64 r = 0;
    if (out.size() >= 8) std::memcpy(&r, out.data(), 8);
    return r;
}

// WM_COPYGLOBALDATA: when a program posts WM_DROPFILES to a window of another one, user32 sends this first, and posts what comes back: memory
// of the receiver with the same content, which DragFinish there frees. user32 makes it; the window itself does not see the message.
static u64 copy_global(Call& c, u64 size, u64 data) {
    const struct {
        u32 size, captured;
        u64 count, pad[3];
        u64 bytes, data;
    } in{sizeof in, 0, 0, {}, size, data};
    std::vector<u8> out;
    u64 handle = 0;
    if (nt_success(user_callback(c, CB_fnCOPYGLOBALDATA, &in, sizeof in, &out)) && out.size() >= 8) std::memcpy(&handle, out.data(), 8);
    return handle;
}

bool receive_sent(Call& c, Queue& q) {
    bool any = false;
    q.looked = now_ms();
    if (!q.ll_keys.empty()) deliver_ll_keys(c, q);
    if (!q.ll_mice.empty()) deliver_ll_mice(c, q);
    while (!q.sent.empty()) {
        Sent* s = q.sent.front();
        q.sent.pop_front();
        size_t depth = q.handling.size();
        q.handling.push_back(s);
        Window* w = window(s->hwnd);
        u32 flags = q.cti ? *gp<u32>(q.cti) : 0;
        if (q.cti && s->kind <= Sent::Callback) *gp<u32>(q.cti) = flags | 2;  // InSendMessage looks at this
        switch (s->kind) {
        case Sent::Send:
        case Sent::Notify:
        case Sent::Callback:
            if (w) {
                any = true;
                u64 r = s->msg == 0x49 && in_session(s->lp) ? copy_global(c, s->wp, s->lp) : call_proc(c, w, s->msg, s->wp, s->lp);
                s = q.handling[depth];  // ReplyMessage puts another one here
                s->result = r;
            }
            break;
        case Sent::Reply:
            if (w) call_client_proc(c, w, s->callback, false, s->msg, s->data, s->result);
            break;
        case Sent::Activate:
            if (w) activate(&c, w);
            break;
        case Sent::Fit:
            if (w) fit_window(c, w);
            break;
        case Sent::Show:
            show_window(c, w, s->msg);
            break;
        case Sent::Place: {
            const i32 after = static_cast<i32>(s->wp);
            const bool lost = (after < -2 || after > 1) && !window(s->wp);  // the window to go behind is no more: the order stays
            set_window_pos(c, w, s->wp, s->at.left, s->at.top, s->at.width(), s->at.height(), s->msg | (lost ? 0x4 /*SWP_NOZORDER*/ : 0));
            break;
        }
        case Sent::Deactivate:
            deactivate(c, q, s->wp);
            break;
        }
        q.handling.resize(depth);
        if (q.cti) *gp<u32>(q.cti) = (*gp<u32>(q.cti) & ~2u) | (flags & 2);
        if (s->text) {
            heap_free(s->text);
            s->text = s->lp = 0;
        }
        if (s->kind == Sent::Callback) {
            if (Queue* f = find_queue(s->from)) {
                s->kind = Sent::Reply;
                f->sent.push_back(s);
                f->notify(QS_SENDMESSAGE);
                continue;
            }
        }
        if (s->kind != Sent::Send || s->orphan) {
            shm_delete(s);
        } else {
            s->done = true;
            if (Queue* f = find_queue(s->from)) f->ev.notify_all();
        }
    }
    return any;
}

namespace {

// What a message points at, when Windows brings that to windows of other programs: it does for those below WM_USER.
struct Pointed {
    enum Kind { None, Data, Text, Buffer, Numbers, Copy, Frame } kind = None;
    u32 in = 0, back = 0;  // Data: how many bytes go there, and back
};
Pointed pointed_at(const Window* w, u32 msg, u64 wp) {
    const u32 style = w->style();
    // Lists that hold numbers of the program and not text
    const bool list = msg >= 0x180 && msg <= 0x1B7, combo = msg >= 0x140 && msg <= 0x163;
    const bool numbers = (style & 0x30) && ((list && !(style & 0x40)) || (combo && !(style & 0x200)));
    const u32 count = static_cast<u32>(std::min<u64>(wp, 0x40000)) * 4;
    switch (msg) {
    case 0x0C: case 0x1A: case 0xC2:                              // WM_SETTEXT, WM_SETTINGCHANGE, EM_REPLACESEL
        return {Pointed::Text};
    case 0x143: case 0x14A: case 0x14C: case 0x14D: case 0x158:   // CB_ADDSTRING ...
    case 0x180: case 0x181: case 0x18C: case 0x18F: case 0x1A2:   // LB_ADDSTRING ...
        return {numbers ? Pointed::None : Pointed::Text};
    case 0x145: case 0x18D: case 0x196: return {Pointed::Text};   // CB_DIR, LB_DIR, LB_ADDFILE
    case 0x0D: case 0xC4: case 0x148: case 0x189:                 // WM_GETTEXT, EM_GETLINE, CB_GETLBTEXT, LB_GETTEXT
        if (numbers) return {Pointed::Data, 0, 8};
        return {Pointed::Buffer};
    case 0xB0: case 0x140: return {Pointed::Numbers};             // EM_GETSEL, CB_GETEDITSEL: wParam points, too
    case 0x4A: return {Pointed::Copy};                            // WM_COPYDATA
    case 0x83:                                                    // WM_NCCALCSIZE
        if (wp) return {Pointed::Frame, 0x38, 0x30};
        return {Pointed::Data, 0x10, 0x10};
    case 0x49: return {Pointed::Data, static_cast<u32>(wp), 0};   // WM_COPYGLOBALDATA
    case 0x24: case 0x46: return {Pointed::Data, 0x28, 0x28};     // WM_GETMINMAXINFO, WM_WINDOWPOSCHANGING
    case 0x47: case 0x53: return {Pointed::Data, 0x28, 0};        // WM_WINDOWPOSCHANGED, WM_HELP
    case 0x7C: return {Pointed::Data, 8, 8};                      // WM_STYLECHANGING, WM_STYLECHANGED
    case 0x7D: return {Pointed::Data, 8, 0};
    case 0x87: return {Pointed::Data, 0x30, 0};                   // WM_GETDLGCODE
    case 0x213: return {Pointed::Data, 0x18, 0x18};               // WM_NEXTMENU
    case 0x214: case 0x216:                                       // WM_SIZING, WM_MOVING
    case 0xB3: case 0xB4: case 0x198:                             // EM_SETRECT, EM_SETRECTNP, LB_GETITEMRECT
        return {Pointed::Data, 0x10, 0x10};
    case 0xB2: case 0x152: return {Pointed::Data, 0, 0x10};       // EM_GETRECT, CB_GETDROPPEDCONTROLRECT
    case 0x2B: return {Pointed::Data, 0x40, 0};                   // WM_DRAWITEM, WM_MEASUREITEM, WM_DELETEITEM, WM_COMPAREITEM
    case 0x2C: return {Pointed::Data, 0x20, 0x20};
    case 0x2D: return {Pointed::Data, 0x20, 0};
    case 0x39: return {Pointed::Data, 0x38, 0};
    case 0xE9: case 0xEA: return {Pointed::Data, 0x1C, 0x1C};     // SBM_SETSCROLLINFO, SBM_GETSCROLLINFO
    case 0xEB: return {Pointed::Data, 0x3C, 0x3C};                // SBM_GETSCROLLBARINFO
    case 0x164: return {Pointed::Data, 0x40, 0x40};               // CB_GETCOMBOBOXINFO
    case 0x229: return {Pointed::Data, 0, 4};                     // WM_MDIGETACTIVE
    case 0xCB: case 0x192: return {Pointed::Data, count, 0};      // EM_SETTABSTOPS, LB_SETTABSTOPS
    case 0x191: return {Pointed::Data, 0, count};                 // LB_GETSELITEMS
    }
    return {};
}

// Pointers in the messages of another process mean nothing here: the data goes through shared memory. Text is in the characters
// of the window; `ask` sends the window a message.
struct Marshal {
    u64 wp, lp, shm = 0;
    u64 out = 0, out_wp = 0;  // the sender's
    u32 msg, unit;
    Pointed what;

    template <class Ask>
    Marshal(const Window* w, u32 m, u64 wp0, u64 lp0, Ask ask) : wp(wp0), lp(lp0), msg(m), unit(w->f<u8>(wnd::state + 2) & 8 ? 1 : 2) {
        if (!in_session(lp)) what = pointed_at(w, msg, wp);
        if (what.kind == Pointed::Numbers && (lp || wp)) {
            shm = heap_alloc(0x10);
            if (wp) out_wp = wp, *gp<u32>(shm) = *gp<u32>(wp), wp = shm;
            if (lp) out = lp, *gp<u32>(shm + 8) = *gp<u32>(lp), lp = shm + 8;
            return;
        }
        if (!lp) return;
        switch (what.kind) {
        case Pointed::None: case Pointed::Numbers: return;
        case Pointed::Text: {
            const u64 n = unit == 1 ? std::strlen(gp<char>(lp)) + 1 : (std::char_traits<char16_t>::length(gp<char16_t>(lp)) + 1) * 2;
            shm = heap_alloc(n);
            std::memcpy(gp<void>(shm), gp<void>(lp), n);
            break;
        }
        case Pointed::Buffer: {
            // How many characters there is room for: that is said, or it is as long as the text.
            u64 room = msg == 0x0D ? wp : msg == 0xC4 ? *gp<u16>(lp) : 0;
            if (msg == 0x148 || msg == 0x189) room = static_cast<u64>(std::max<i32>(0, static_cast<i32>(ask(msg + 1, wp)))) + 1;
            room = std::min<u64>(room, 0x100000);
            if (msg == 0x0D) wp = room;
            what.back = static_cast<u32>(room) * unit;
            shm = heap_alloc(what.back + 2);
            std::memset(gp<void>(shm), 0, what.back + 2);
            if (msg == 0xC4) *gp<u16>(shm) = static_cast<u16>(room);
            break;
        }
        case Pointed::Copy: {  // {dwData, cbData, lpData}
            const u32 n = *gp<u32>(lp + 8);
            const u64 data = *gp<u64>(lp + 16);
            shm = heap_alloc(0x20 + u64(n));
            *gp<u64>(shm) = *gp<u64>(lp);
            *gp<u32>(shm + 8) = n;
            *gp<u64>(shm + 16) = data && n ? shm + 0x20 : 0;
            if (data && n) std::memcpy(gp<void>(shm + 0x20), gp<void>(data), n);
            break;
        }
        case Pointed::Frame: case Pointed::Data:
            shm = heap_alloc(std::max(what.in, what.back) + 0x28);
            std::memset(gp<void>(shm), 0, what.back);
            std::memcpy(gp<void>(shm), gp<void>(lp), what.in);
            if (const u64 at = what.kind == Pointed::Frame ? *gp<u64>(lp + 0x30) : 0) {  // NCCALCSIZE_PARAMS {RECT[3], WINDOWPOS*}
                std::memcpy(gp<void>(shm + 0x38), gp<void>(at), 0x28);
                *gp<u64>(shm + 0x30) = shm + 0x38;
            }
            break;
        }
        out = lp;
        lp = shm;
    }
    ~Marshal() { heap_free(shm); }
    void finish(u64 result) {
        if (!shm) return;
        if (what.kind == Pointed::Numbers) {
            if (out_wp) *gp<u32>(out_wp) = *gp<u32>(shm);
            if (out) *gp<u32>(out) = *gp<u32>(shm + 8);
            return;
        }
        const i32 r = static_cast<i32>(result);
        u64 n = what.back;
        if (what.kind == Pointed::Buffer) n = r < 0 ? 0 : std::min<u64>((u64(r) + (msg == 0xC4 ? 0 : 1)) * unit, n);  // EM_GETLINE does not end it
        else if (msg == 0x191) n = r < 0 ? 0 : std::min<u64>(u64(r) * 4, n);
        else if (msg == 0x148 || msg == 0x189) n = r < 0 ? 0 : g_wow ? 4 : 8;  // a number of the program's
        if (n) std::memcpy(gp<void>(out), gp<void>(shm), n);
    }
    Marshal(const Marshal&) = delete;
};

}  // namespace

// Records Shell_NotifyIconW traffic sent to Shell_TrayWnd so a desktop host (e.g. Linux) can mirror tray icons.
static void watch_tray(Window* w, u32 msg, u64 lp) {
    if (msg != 0x4A || !lp || !w->cls || str(w->cls->name) != u"Shell_TrayWnd") return;
    if (!AddressSpace::get().readable(lp, 24)) return;
    const u64 dwData = *gp<u64>(lp);
    const u32 cbData = *gp<u32>(lp + 8);
    const u64 lpData = *gp<u64>(lp + 16);
    if (dwData != 1 || !lpData || cbData < 40 || !AddressSpace::get().readable(lpData, cbData)) return;
    if (*gp<u32>(lpData) != 0x34753423) return;
    const u32 nim = *gp<u32>(lpData + 4);
    const u64 nid_hwnd = *gp<u32>(lpData + 12);
    const u32 nid_id = *gp<u32>(lpData + 16);
    const u32 nid_flags = *gp<u32>(lpData + 20);
    Display& d = display();
    u32 idx = d.tray_count;
    for (u32 i = 0; i < d.tray_count; ++i)
        if (d.tray[i].hwnd == nid_hwnd && d.tray[i].id == nid_id) { idx = i; break; }
    if (nim == 2 /*NIM_DELETE*/) {
        if (idx < d.tray_count) {
            for (u32 i = idx + 1; i < d.tray_count; ++i) d.tray[i - 1] = d.tray[i];
            --d.tray_count;
            d.tray_seq.fetch_add(1);
            d.ev.notify_all();
        }
        return;
    }
    if (nim == 4 /*NIM_SETVERSION*/) {
        if (idx < d.tray_count && cbData >= 812) d.tray[idx].version = *gp<u32>(lpData + 808);
        return;
    }
    if (nim != 0 /*NIM_ADD*/ && nim != 1 /*NIM_MODIFY*/) return;
    if (idx == d.tray_count) {
        if (d.tray_count >= 16) return;
        d.tray[idx] = TrayIcon{};
        d.tray[idx].hwnd = nid_hwnd;
        d.tray[idx].id = nid_id;
        ++d.tray_count;
    }
    TrayIcon& t = d.tray[idx];
    if (nid_flags & 1 /*NIF_MESSAGE*/) t.callback = *gp<u32>(lpData + 24);
    if (nid_flags & 2 /*NIF_ICON*/) t.icon = *gp<u32>(lpData + 28);
    if ((nid_flags & 4 /*NIF_TIP*/) && cbData >= 288) {
        const char16_t* p = gp<char16_t>(lpData + 32);
        size_t len = 0;
        while (len < 128 && p[len]) ++len;
        std::string utf8 = cp_from_utf16(65001, std::u16string(p, len));
        for (char& ch : utf8)
            if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
        std::snprintf(t.tip, sizeof t.tip, "%s", utf8.c_str());
    }
    if ((nid_flags & 8 /*NIF_STATE*/) && cbData >= 296) {
        const u32 state = *gp<u32>(lpData + 288), mask = *gp<u32>(lpData + 292);
        if (mask & 1 /*NIS_HIDDEN*/) t.hidden = (state & 1) != 0;
    }
    ++t.seq;
    d.tray_seq.fetch_add(1);
    d.ev.notify_all();
}

// Records Shell_NotifyIconW balloon notifications (NIF_INFO) sent to Shell_TrayWnd so a desktop host can show native notifications.
static void watch_notify(Window* w, u32 msg, u64 lp) {
    if (msg != 0x4A || !lp || !w->cls || str(w->cls->name) != u"Shell_TrayWnd") return;
    if (!AddressSpace::get().readable(lp, 24)) return;
    const u64 dwData = *gp<u64>(lp);
    const u32 cbData = *gp<u32>(lp + 8);
    const u64 lpData = *gp<u64>(lp + 16);
    if (dwData != 1 || !lpData || cbData < 940 || !AddressSpace::get().readable(lpData, cbData)) return;
    if (*gp<u32>(lpData) != 0x34753423) return;
    const u32 nim = *gp<u32>(lpData + 4);
    const u32 flags = *gp<u32>(lpData + 20);
    if ((nim != 0 /*NIM_ADD*/ && nim != 1 /*NIM_MODIFY*/) || !(flags & 0x10 /*NIF_INFO*/)) return;
    auto clean = [](const char16_t* p, size_t max_chars) {
        size_t len = 0;
        while (len < max_chars && p[len]) ++len;
        std::string s = cp_from_utf16(65001, std::u16string(p, len));
        for (char& ch : s)
            if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
        return s;
    };
    const std::string body = clean(gp<char16_t>(lpData + 296), 256);
    const std::string title = clean(gp<char16_t>(lpData + 812), 64);
    if (title.empty() && body.empty()) return;
    Display& d = display();
    std::snprintf(d.notify_title, sizeof d.notify_title, "%s", title.c_str());
    std::snprintf(d.notify_body, sizeof d.notify_body, "%s", body.c_str());
    d.notify_seq.fetch_add(1);
    d.ev.notify_all();
}

u64 send_message(Call& c, Window* w, u32 msg, u64 wp, u64 lp, u32 timeout_ms, bool* ok, bool unless_hung) {
    if (ok) *ok = false;
    if (!w || w->dead) return 0;
    if (msg == 0x49 && wp > 16 << 20) return 0;  // more than shared memory should have to take
    if (msg == 0x4A /*WM_COPYDATA*/ && on_desktop()) watch_tray(w, msg, lp), watch_notify(w, msg, lp);
    u32 me = self(c);
    if (w->tid == me || w->tid == 0) {
        if (ok) *ok = true;
        return call_proc(c, w, msg, wp, lp);
    }
    const u32 receiver = w->tid;
    Queue* to = find_queue(receiver);
    if (!to) return 0;
    Queue& q = queue_of(me);
    bool foreign = w->pid != current_pid();
    std::optional<Marshal> there;
    if (foreign) {
        there.emplace(w, msg, wp, lp, [&](u32 m, u64 a) { return send_message(c, w, m, a, 0, timeout_ms, nullptr, unless_hung); });
        to = find_queue(receiver);
        if (!to || w->dead) return 0;
    }
    auto* s = shm_new<Sent>();
    s->hwnd = w->hwnd;
    s->msg = msg;
    s->wp = there ? there->wp : wp;
    s->lp = there ? there->lp : lp;
    s->from = me;
    to->sent.push_back(s);
    to->notify(QS_SENDMESSAGE);
    u64 end = timeout_ms ? now_ms() + timeout_ms : ~0ull;
    while (!s->done) {
        receive_sent(c, q);
        if (s->done) break;
        u64 t = now_ms();
        to = unless_hung ? find_queue(receiver) : nullptr;
        if (t >= end || (to && hung(*to))) {
            s->orphan = true;
            // The receiver may still read the data: leave it to it.
            if (there) there->shm = 0;
            return 0;
        }
        u32 seen = q.ev.seq.load();
        u32 depth = user_unlock_all();
        q.ev.wait(seen, std::min<u64>(end - t, 1000));
        user_relock(depth);
    }
    u64 r = s->result;
    shm_delete(s);
    if (there) there->finish(r);
    if (ok) *ok = true;
    return r;
}

// The sender goes on before the message is looked at, so what it points to is copied: what settings have changed is told to all
// windows in this way, and how the power is to those that asked for it. Windows passes no other pointers like this (ERROR_MESSAGE_SYNC_ONLY): false.
static bool carry(Window* w, u32 msg, u64 wp, u64& lp, u64& text) {
    if (!lp || lp == ~0ull) return true;
    if (msg == 0x218 && wp == 0x8013) {  // PBT_POWERSETTINGCHANGE: {GUID, u32 length, value}, which user32 frees when it has sent it
        if (w->pid != current_pid() || !AddressSpace::get().readable(lp, 20)) return false;
        const u64 size = 20 + u64{*gp<u32>(lp + 16)};
        if (size > 0x10000 || !AddressSpace::get().readable(lp, size)) return false;
        text = heap_alloc(size);
        std::memcpy(gp<void>(text), gp<void>(lp), size);
        lp = text;
        return true;
    }
    if (msg != 0x1A) return in_session(lp) || w->pid == current_pid() || pointed_at(w, msg, wp).kind == Pointed::None;
    if (!AddressSpace::get().readable(lp, 2)) return false;
    const bool ansi = w->f<u8>(wnd::state + 2) & 8;  // the text is already what the window wants
    const u64 size = ansi ? std::strlen(gp<char>(lp)) + 1 : (std::char_traits<char16_t>::length(gp<char16_t>(lp)) + 1) * 2;
    text = heap_alloc(size);
    std::memcpy(gp<void>(text), gp<void>(lp), size);
    lp = text;
    return true;
}

static void push_sent(Queue& to, Sent::Kind kind, u64 hwnd, u32 msg, u64 wp, u64 lp, u64 text = 0, const Rect& at = {}) {
    auto* s = shm_new<Sent>();
    s->at = at;
    s->text = text;
    s->kind = kind;
    s->hwnd = hwnd;
    s->msg = msg;
    s->wp = wp;
    s->lp = lp;
    to.sent.push_back(s);
    to.notify(QS_SENDMESSAGE);
}

void fit_later(Window* w) {
    if (Queue* q = w->tid ? find_queue(w->tid) : nullptr) push_sent(*q, Sent::Fit, w->hwnd, 0, 0, 0);
}

bool leave_to_thread(Call& c, Window* w, Sent::Kind kind, u32 what, u64 after, const Rect& at) {
    Queue* q = w->tid != self(c) ? find_queue(w->tid) : nullptr;
    if (q) push_sent(*q, kind, w->hwnd, what, after, 0, 0, at);
    return q != nullptr;
}

void send_notify(Window* w, u32 msg, u64 wp, u64 lp) {
    u64 text = 0;
    if (w && w->tid)
        if (Queue* q = find_queue(w->tid); q && carry(w, msg, wp, lp, text)) push_sent(*q, Sent::Notify, w->hwnd, msg, wp, lp, text);
}

// The sender goes on now; the message is still being worked on, with nobody waiting.
bool reply_message(Call& c, u64 result) {
    Queue& q = queue_of(self(c));
    if (q.handling.empty()) return false;
    Sent* s = q.handling.back();
    if (s->kind != Sent::Send || s->replied) return false;
    auto* rest = shm_new<Sent>(*s);
    rest->replied = rest->orphan = true;
    q.handling.back() = rest;
    if (s->orphan) {
        shm_delete(s);
        return true;
    }
    s->result = result;
    s->done = true;
    if (Queue* f = find_queue(s->from)) f->ev.notify_all();
    return true;
}

void send_callback(Call& c, Window* w, u32 msg, u64 wp, u64 lp, u64 callback, u64 data) {
    if (w->tid == self(c)) {
        u64 hwnd = w->hwnd, r = send_message(c, w, msg, wp, lp);
        if (Window* still = window(hwnd)) call_client_proc(c, still, callback, false, msg, data, r);
        return;
    }
    Queue* q = find_queue(w->tid);
    u64 text = 0;
    if (!q || !carry(w, msg, wp, lp, text)) return;
    auto* s = shm_new<Sent>();
    s->text = text;
    s->kind = Sent::Callback;
    s->hwnd = w->hwnd;
    s->msg = msg;
    s->wp = wp;
    s->lp = lp;
    s->callback = callback;
    s->data = data;
    s->from = self(c);
    q->sent.push_back(s);
    q->notify(QS_SENDMESSAGE);
}

Msg message_now(u64 hwnd, u32 msg, u64 wp, u64 lp) {
    Msg m{hwnd, msg, wp, lp, static_cast<u32>(now_ms())};
    cursor_pos(m.x, m.y);
    return m;
}

static void post(Queue& q, const Msg& m) {
    q.posted.push_back(m);
    q.notify(QS_POSTMESSAGE | QS_ALLPOSTMESSAGE);
}

void post_message(Window* w, u32 msg, u64 wp, u64 lp) {
    if (w && w->tid) post(queue_of(w->tid), message_now(w->hwnd, msg, wp, lp));
}

void post_thread_message(u32 tid, u32 msg, u64 wp, u64 lp) {
    if (Queue* q = find_queue(tid)) post(*q, message_now(0, msg, wp, lp));
}

// ---- input --------------------------------------------------------------------------------

namespace {

u32 g_beeps = 0;

void touch_does(Window* w, u64 hit, i32 x, i32 y) {
    // A finger that moves scrolls, but not where there is something to take hold of.
    // The last two are PocketNT's viewer of pictures (swipe to next) and Quick Settings (brightness/volume sliders).
    static const char16_t* const kHandles[] = {u"msctls_trackbar32", u"SysHeader32", u"ScrollBar", u"SysTabControl32", u"PntPictures", u"PntQuickStatus"};
    bool drag = hit != 1;
    const std::u16string name = w->cls ? str(w->cls->name) : u"";
    for (auto* k : kHandles) drag = drag || name == k;
    if (w->top()->cls && str(w->top()->cls->name) == u"Progman") drag = true;
    const u32 shape = cursor_shape(input_state().cursor);
    if (shape >= 32642 && shape <= 32646) drag = true;  // the arrows that size and move
    // A cross, a pen or a pointer that the program has drawn itself: a brush, a hand that takes the page along, a game's.
    if (shape == 1 || shape == 32515 || shape == 32631) drag = true;
    Input& in = input_state();
    in.touch_x = x;
    in.touch_y = y;
    in.touch = drag ? 2 : 1;
    display().ev.notify_all();
}

// What an input sink takes goes to its window, in the thread of that. No other window hears of it, nor is asked. From a press on all
// goes there, until the last button is up.
bool give_to_sink(Call& c, Queue& q, Msg m, Window* w) {
    Input& in = input_state();
    const bool wheel = m.message == 0x20A || m.message == 0x20E;
    const u32 held = m.wParam & 0x73;
    u64 to_activate = 0;  // after the sink has heard of the press; not as by the mouse, and also a window that says it does not want to be
    if (in.sink_held && !held && m.message == 0x200) in.sink_held = false;  // where it was let go, nobody said
    if (in.sink_held && window(in.sink.hwnd)) {
        m.sink = in.sink;
    } else if (!input_sink_at(w, m.x, m.y, m.sink) || !window(m.sink.hwnd)) {
        if (!wheel && !m.still) leave_sink();
        return false;
    }
    if (!wheel && !m.still && !in.sink_held) {
        leave_sink(&m);
        if (held && m.message != 0x200) {
            in.sink = m.sink, in.sink_held = true;
            if (const u64 t = w->top()->hwnd; q.active != t || foreground_thread() != q.tid) to_activate = t;
        }
    }
    Window* to = window(m.sink.hwnd);
    if (!to) return true;
    Queue& o = queue_of(to->tid);
    if (!wheel) {
        check_leave(m.x, m.y, to, true);
        if (in.sink.hwnd != to->hwnd && o.cursor) in.cursor = o.cursor;
        if (!m.still) in.sink = m.sink;
        if (!held) in.sink_held = false;
        if (m.message == 0x200) touch_does(to, 1, m.x, m.y);
    }
    m.raw = false;
    m.hwnd = to->hwnd;
    m.keys = m.wParam & 0xFFFF;
    m.lParam = wheel ? u64(u32(m.x) & 0xFFFF) | (u64(u32(m.y) & 0xFFFF) << 16)
                     : u64(u32(client_x(to, m.x)) & 0xFFFF) | (u64(u32(m.y - to->client().top) & 0xFFFF) << 16);
    if (m.message == 0x200 && !o.input.empty() && o.input.back().message == 0x200 && !o.input.back().told && o.input.back().sink.hwnd == to->hwnd && (o.input.back().still || !m.still)) m.left = o.input.back().left, o.input.back() = m;
    else o.input.push_back(m);
    o.notify(m.message == 0x200 ? 0x2 : 0x4);
    if (to_activate) activate(&c, window(to_activate));
    return true;
}

// The window of a mouse event, and what part of it: asks the windows (WM_NCHITTEST), has a
// click activate the window, sets the cursor. False when the event goes nowhere.
bool resolve_mouse(Call& c, Queue& q, Msg& m) {
    m.raw = false;
    if (m.still && (m.x != input_state().x || m.y != input_state().y)) return false;  // the mouse has moved since, and that was told
    Window* w = q.capture ? window(q.capture) : window_from_point(m.x, m.y);
    bool captured = q.capture && w;
    if (captured) input_state().sink_held = false;
    else if (Window* s = input_state().sink_held ? window(input_state().sink.hwnd) : nullptr) w = s;
    if (pointer_holds && !(m.wParam & 0x73) && (m.message == 0x200 || m.message == 0x20A || m.message == 0x20E)) pointer_holds = 0;  // it was let go in a loop of ours
    Window* held = !captured ? window(pointer_holds) : nullptr;
    if (held) w = held;
    if (!w) return false;
    if (w->tid != q.tid) {
        if (Queue* o = find_queue(w->tid)) {
            m.raw = true;
            m.hwnd = w->hwnd;
            o->input.push_back(m);
            o->notify(QS_INPUT);
        }
        return false;
    }
    if (!captured && !held && enabled(w) && give_to_sink(c, q, m, w)) return false;
    m.keys = m.wParam & 0xFFFF;
    const u64 side = m.message == 0x20B || m.message == 0x20C ? m.wParam & 0xFFFF0000 : 0;  // which of the two buttons there
    bool down = m.message == 0x201 || m.message == 0x204 || m.message == 0x207 || m.message == 0x20B;
    u64 point = u64(u32(m.x) & 0xFFFF) | (u64(u32(m.y) & 0xFFFF) << 16);
    if (!captured && !enabled(w)) {
        // The owner of a modal dialog: a click brings the dialog up.
        if (down) {
            ++g_beeps;
            Window* t = w->top();
            for (Window* k = desktop()->first_child(); k; k = k->next())
                if (k->owner() == t && k->visible() && enabled(k)) {
                    activate(&c, k);
                    break;
                }
        }
        return false;
    }
    u64 hit = 1;
    if (!captured) {
        for (int guard = held ? 32 : 0; guard < 32; ++guard) {
            hit = send_message(c, w, 0x84 /*WM_NCHITTEST*/, 0, point);
            if (w->dead) return false;
            if (static_cast<i32>(hit) != -1) break;  // HTTRANSPARENT: what is behind it
            Window* p = w->parent();
            Window* behind = nullptr;
            for (Window* k = w->next(); k && !behind; k = k->next()) {
                const Rect& r = k->rect();
                if (k->visible() && k->tid == q.tid && m.x >= r.left && m.x < r.right && m.y >= r.top && m.y < r.bottom)
                    behind = k;
            }
            if (!behind && p && p != desktop()) behind = p;
            if (!behind) return false;
            w = behind;
        }
        if (m.still || input_state().over_sink) check_leave(m.x, m.y, w);
        // The frame is drawn here, not by the program: its buttons are where they are seen, whichever part of the caption the window
        // says it is. Windows' theme says narrower ones than are drawn. Where the client area covers the frame, the program decides.
        const Rect& cr = w->client();
        bool in_client = m.x >= cr.left && m.x < cr.right && m.y >= cr.top && m.y < cr.bottom;
        bool ours = false;
        const Rect& wr = w->rect();
        const i32 side = frame_width(w);
        if (!held && !in_client && (hit == 8 || hit == 9 || hit == 20) && m.x >= wr.left + side && m.x < wr.right - side) hit = 2;
        if (hit == 2 && (w->glass || !in_client))
            for (u32 b : {20u, 9u, 8u}) {
                Rect r = button_rect(w, b);
                if (m.x >= r.left && m.x < r.right && m.y >= r.top && m.y < r.bottom) {
                    hit = b;
                    ours = w->glass;
                }
            }
        if (down) {
            u64 h = w->hwnd;
            for (Window *k = w, *p; k->child() && (p = k->parent()) && p != desktop(); k = p) {
                if (k->exstyle() & WS_EX_NOPARENTNOTIFY) continue;
                Rect pc = p->client();
                send_message(c, p, 0x210 /*WM_PARENTNOTIFY*/, m.message,
                             u64(u32(client_x(p, m.x)) & 0xFFFF) | (u64(u32(m.y - pc.top) & 0xFFFF) << 16));
                if (w->dead) return false;
            }
            Window* t = w->top();
            if (q.active != t->hwnd || foreground_thread() != q.tid) {
                u64 r = send_message(c, w, 0x21 /*WM_MOUSEACTIVATE*/, t->hwnd, hit | (u64(m.message) << 16));
                if (!window(h)) return false;
                if (r == 0 || r == 1 || r == 2) activate(&c, t, true);
                if (!window(h) || r == 2 || r == 4) return false;
            }
        }
        if (!pointers_on()) send_message(c, w, 0x20 /*WM_SETCURSOR*/, w->hwnd, (hit & 0xFFFF) | (u64(m.message) << 16));  // or when it is taken
        if (w->dead) return false;
        if (!down) touch_does(w, hit, m.x, m.y);
        // A program that extends the frame and does not know the button is there would drop the press.
        if (ours && (m.message == 0x201 || m.message == 0x203)) {
            track_button(c, w, static_cast<u32>(hit));
            return false;
        }
    }
    m.hwnd = w->hwnd;
    u32 msg = m.message;
    if (hit == 1) {
        Rect cl = w->client();
        m.lParam = u64(u32(client_x(w, m.x)) & 0xFFFF) | (u64(u32(m.y - cl.top) & 0xFFFF) << 16);
    } else {
        m.message = msg - 0x200 + 0xA0;
        m.wParam = side ? (hit & 0xFFFF) | side : hit;
        m.lParam = point;
    }
    if (down) {
        Input& in = input_state();
        bool again = in.click_hwnd == m.hwnd && in.click_msg == (msg | side) && m.time - in.click_time <= 500 &&
                     std::abs(m.x - in.click_x) <= dp(8) && std::abs(m.y - in.click_y) <= dp(8);  // a finger is less exact
        if (again && (hit != 1 || (w->cls->style & 8 /*CS_DBLCLKS*/))) m.message += 2;
        in.click_hwnd = again ? 0 : m.hwnd;
        in.click_msg = msg | static_cast<u32>(side);
        in.click_time = m.time;
        in.click_x = m.x;
        in.click_y = m.y;
    }
    return true;
}

// The queue and hooks keep raw mouse IDs. Filter the app-facing message by
// its delivered ID without mutating a queued event (in particular on a peek).
static u32 delivery_id(const Msg& m, bool promote) {
    if (!promote || m.told || m.still || !(in_range(m.message, m.message, 0x200, 0x20E) || in_range(m.message, m.message, 0xA0, 0xAD))) return m.message;
    return pointer_id(m) - (m.message < 0x200 ? 4 : 0);  // WM_NCPOINTERUPDATE and the others
}

bool take_input(Call& c, Queue& q, u64 hwnd, u32 lo, u32 hi, bool remove, Msg& m, bool to_client) {
    const bool promote = to_client && pointers_on();
    for (size_t i = 0; i < q.input.size();) {
        // Also where only the mouse is asked for: the finger may turn out to be one.
        if (q.input[i].frame && !touch_for_program(c, q, i)) {
            i = 0;
            continue;
        }
        if (q.input[i].raw) {
            if (!in_range(lo, hi, 0x200, 0x20E) && !in_range(lo, hi, 0xA0, 0xAD) &&
                !(promote && in_range(lo, hi, 0x241, 0x24F))) {
                ++i;
                continue;
            }
            Msg r = q.input[i];
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
            if (!resolve_mouse(c, q, r)) {
                i = 0;
                continue;
            }
            // Anything may have come meanwhile; this is still the oldest.
            i = std::min(i, q.input.size());
            q.input.insert(q.input.begin() + static_cast<ptrdiff_t>(i), r);
        }
        if (const Msg one = q.input[i]; (one.message == 0x20A || one.message == 0x20E) && !one.sink.hwnd && !q.capture) {  // the wheel
            Window* w = window(one.hwnd);
            SinkPlace at;
            if (w && enabled(w) && (input_state().sink_held || input_sink_at(w, one.x, one.y, at))) {
                q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
                if (give_to_sink(c, q, one, w)) {
                    i = 0;
                    continue;
                }
                q.input.insert(q.input.begin() + static_cast<ptrdiff_t>(std::min(i, q.input.size())), one);
            }
        }
        if (Msg one = q.input[i]; one.told && !as_mouse_too(one) && !to_client) {  // a loop of ours in what the window does for it
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
            continue;
        } else if (const u32 id = mouse_id(one); one.told == 1 && as_mouse_too(one) && !one.sink.hwnd && !q.capture && (id == 0x202 || id == 0x205 || id == 0x208 || id == 0x20C)) {
            // Let go outside of the window that has heard of it as of a pointer: as one of the mouse it is for the one there.
            q.input[i].told = 2;
            if (Window* w = window_from_point(one.x, one.y); w && w->hwnd != one.hwnd) {
                q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
                one.wParam = one.keys | (id == 0x20C ? one.wParam & 0xFFFF0000 : 0), one.message = id, one.told = 0;
                if (resolve_mouse(c, q, one)) {
                    one.told = 2;
                    i = std::min(i, q.input.size());
                    q.input.insert(q.input.begin() + static_cast<ptrdiff_t>(i), one);
                } else {
                    i = 0;
                }
                continue;
            }
            q.input[i].told = 1;
        }
        Msg delivered = q.input[i];
        delivered.message = delivery_id(delivered, promote);
        // Who asks for the messages of the mouse alone gets those of a pointer, too.
        if (!filter_ok(delivered, hwnd, lo, hi) && !filter_ok(q.input[i], hwnd, lo, hi)) {
            ++i;
            continue;
        }
        const Msg whole = q.input[i];
        m = whole;
        if (m.message >= 0x100 && m.message <= 0x101 && static_cast<u16>(m.wParam) == 0xE7 /*VK_PACKET*/) {
            q.packet = static_cast<char16_t>(m.wParam >> 16);  // for TranslateMessage; the program sees the key alone
            m.wParam = 0xE7;
        } else if (m.message == 0x100 || m.message == 0x104) {
            q.types[m.wParam & 0xFF] = static_cast<char16_t>(m.wParam >> 16);  // the same (key)
            m.wParam &= 0xFFFF;
        }
        const bool key = m.message >= 0x100 && m.message <= 0x105 && !(m.message & 2);
        const bool mouse = in_range(m.message, m.message, 0x200, 0x20E) || in_range(m.message, m.message, 0xA0, 0xAD);
        const bool wheel = m.message == 0x20A || m.message == 0x20E, first = delivered.message != whole.message;
        const bool done = whole.told && !as_mouse_too(whole);  // and is only looked at
        if ((key && hooked(c, WH_KEYBOARD)) || (mouse && !(wheel && (first || done)) && hooked(c, WH_MOUSE))) {
            // The queue may change while the hook runs: the message is out of it for the time.
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
            const u32 code = remove ? 0 : 3;  // HC_ACTION, HC_NOREMOVE
            u64 refused;
            if (key) {
                refused = call_hooks(c, WH_KEYBOARD, code, m.wParam, m.lParam);
            } else {
                struct { i32 x, y; u64 hwnd; u32 hit, pad; u64 extra; u32 data, pad2; } mh{};
                mh.x = m.x, mh.y = m.y, mh.hwnd = m.hwnd;
                mh.hit = m.message < 0x200 ? static_cast<u32>(m.wParam) : 1;
                mh.data = m.message >= 0x20A ? static_cast<u32>(m.wParam) & 0xFFFF0000 : 0;
                refused = call_hooks(c, WH_MOUSE, code, m.message, reinterpret_cast<u64>(&mh));
            }
            i = std::min(i, q.input.size());
            if (refused) {
                call_hooks(c, WH_CBT, key ? HCBT_KEYSKIPPED : HCBT_CLICKSKIPPED, key ? m.wParam : m.message, key ? m.lParam : 0);
                i = 0;
                continue;
            }
            q.input.insert(q.input.begin() + static_cast<ptrdiff_t>(i), whole);
        }
        if (remove && whole.told && !as_mouse_too(whole)) {  // the window has done what there was to do
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }
        if (remove) {
            q.input.erase(q.input.begin() + static_cast<ptrdiff_t>(i));
            if (m.frame) touch_taken(m);
            if (m.message >= 0x100 && m.message <= 0x105 && !(m.message & 2)) {
                u8 vk = static_cast<u8>(m.wParam);
                // WM_KEYDOWN carries VK_SHIFT for both sides. GetKeyState must reflect the scan code of this message.
                if (vk == 0x10) vk = ((m.lParam >> 16) & 0xFF) == 0x36 ? 0xA1 : 0xA0;
                if ((vk == 0x11 || vk == 0x12) && (m.lParam & (1 << 24))) vk = vk == 0x11 ? 0xA3 : 0xA5;
                set_key(q.keys, vk, !(m.message & 1));
                // The help key alone: WM_KEYF1, which comes before the key is let go.
                if (to_client && m.message == 0x100 && vk == 0x70 && !(key_modifiers(q.keys) & 7))
                    if (Window* w = window(m.hwnd)) post_message(w, 0x4D, 0, 0);
            }
            // A tap is let go before anyone looks: with the press the button is down all the same, or DirectUI drops the click.
            if (mouse) {
                const u32 which = m.message - (m.message >= 0x200 ? 0x200 : 0xA0);  // 1 down, 2 up, 3 twice, then the same for the others
                static constexpr u8 kVk[] = {1, 2, 4};  // VK_LBUTTON, VK_RBUTTON, VK_MBUTTON
                if (which >= 1 && which <= 9) set_key(q.keys, kVk[(which - 1) / 3], which % 3 != 2);
            }
            // Nothing more to come: the thread's view of the keyboard is the current one.
            if (q.input.empty()) std::memcpy(q.keys, input_state().keys, sizeof q.keys);
        }
        // With the number of the message itself at first, then as for a program that hears of the mouse alone.
        const auto set_cursor = [&](u32 id) {
            if (Window* w = remove && mouse && !wheel && !m.sink.hwnd && !q.capture && pointers_on() ? window(m.hwnd) : nullptr)
                send_message(c, w, 0x20 /*WM_SETCURSOR*/, w->hwnd, (m.message < 0x200 ? m.wParam & 0xFFFF : 1) | u64(id) << 16);
        };
        if (!first) set_cursor(mouse_id(m) - (twice(m) ? 2 : 0));
        // Promote only on delivery to the application. Internal tracking loops
        // (move/size, caption buttons, menus) need WM_LBUTTONUP to drop capture.
        if (first) {
            Input& in = input_state();
            const bool over = remove && !wheel && !m.sink.hwnd;
            if (over) leave_pointed(window(m.hwnd));
            if (Window* was = remove ? window(over && in.pointed != m.hwnd ? in.pointed : m.left) : nullptr) send_message(c, was, 0x24A /*WM_POINTERLEAVE*/, (pointer_flags(pointer_message) & 0xFFFF) << 16 | 1, 0);
            set_cursor(m.message);
            if (remove) {
                ++pointer_frame;
                const u32 id = pointer_id(m);
                if (pointer_id(pointer_message) == 0x247 || id == 0x246) pointer_promoted = false;
                pointer_left = false;
                if (id == 0x246 && over && m.message >= 0x200 && !q.capture) pointer_holds = m.hwnd, in.pointed_held = in.buttons ? m.hwnd : 0;
                if (id == 0x247) pointer_holds = in.pointed_held = 0;
            }
            m.pointer_delivery = true;
            if (!m.pointer_counter) m.pointer_counter = performance_counter();
            pointer_message = m, pointer_known = true;
            if (over) {
                in.pointed = m.hwnd, in.pointed_flags = pointer_flags(m) & 0xFFFF;
                if (!q.capture && !in.buttons) leave_pointed(window(in.over));  // it has gone elsewhere since
            }
            if (remove) {  // it stays, as one of the mouse
                std::erase_if(q.input, [](const Msg& o) { return o.told; });
                Msg again = whole;
                again.told = 1, again.left = 0, again.still = false;
                q.input.insert(q.input.begin() + static_cast<ptrdiff_t>(std::min(i, q.input.size())), again);
            }
            if (m.sink.hwnd && m.sink.hwnd == in.sink.hwnd) in.sink_flags = pointer_flags(m) & 0xFFFF;
            m.message = delivered.message;
            m.wParam = (m.message >= 0x24E ? m.wParam >> 16 & 0xFFFF : pointer_flags(m) & 0xFFFF) << 16 | 1;
            m.lParam = (u32(m.y) << 16) | u16(m.x);
        }
        return true;
    }
    return false;
}

}  // namespace

bool next_message(Call& c, Queue& q, u64 hwnd, u32 lo, u32 hi, bool remove, Msg& m, bool to_client) {
    receive_sent(c, q);
    look_under_mouse();
    if (!q.events.empty()) deliver_events(c, q);
    if (lo == 0 && hi == 0) {
        looked_at(q, ~0u);
    } else {  // only at what these numbers can be
        auto among = [&](u32 a, u32 b) { return lo <= b && hi >= a; };
        u32 bits = ~0u;
        if (!among(0x100, 0x109)) bits &= ~1u;                         // QS_KEY
        if (!among(0x200, 0x20E) && !among(0xA0, 0xAD) && !(touch_screen() && among(0x245, 0x24A)) &&
            !(to_client && pointers_on() && among(0x241, 0x24F))) bits &= ~6u;  // QS_MOUSE
        if (!among(0x113, 0x118)) bits &= ~QS_TIMER;
        if (!among(0x0F, 0x0F)) bits &= ~QS_PAINT;
        looked_at(q, bits);
    }
    for (auto it = q.posted.begin(); it != q.posted.end(); ++it) {
        if (!filter_ok(*it, hwnd, lo, hi)) continue;
        m = *it;
        if (remove) {
            q.posted.erase(it);
            // A window's posted CoreMessaging notification is delivered before
            // Get/PeekMessage returns it, with bit 31 set in the returned wParam.
            // The receiver can recognize that marker upon DispatchMessage. A
            // non-removing peek or a thread message does not dispatch it.
            // Unlink first: the callback can pump again or destroy its window.
            if (m.message == 0x60) {
                if (Window* w = window(m.hwnd); w && w->tid == q.tid && !w->dead) {
                    call_proc(c, w, m.message, m.wParam, m.lParam);
                    m.wParam |= 0x80000000ull;
                }
            }
        }
        return true;
    }
    if (q.quit) {
        m = message_now(0, WM_QUIT, static_cast<u64>(static_cast<i64>(q.exit_code)));
        if (remove) q.quit = false;
        return true;
    }
    if (take_input(c, q, hwnd, lo, hi, remove, m, to_client)) return true;
    receive_sent(c, q);
    if (q.paint_pending && in_range(lo, hi, WM_PAINT, WM_PAINT)) {
        if (Window* w = window_to_paint(c, q.tid)) {
            const Msg pm = message_now(w->hwnd, WM_PAINT);
            if (filter_ok(pm, hwnd, lo, hi)) {
                if (remove) w->internal_paint = false;  // told once
                m = pm;
                return true;
            }
        } else {
            q.paint_pending = false;
        }
    }
    u64 t = now_ms();
    if ((q.track_flags & 1) && t >= q.hover_due) {
        q.track_flags &= ~1u;
        if (Window* w = window(q.track_hwnd)) {
            i32 x, y;
            cursor_pos(x, y);
            Rect cl = w->client();
            post_message(w, 0x2A1 /*WM_MOUSEHOVER*/, mouse_keys(),
                         u64(u32(client_x(w, x)) & 0xFFFF) | (u64(u32(y - cl.top) & 0xFFFF) << 16));
        }
    }
    for (auto& tm : q.timers) {
        if (tm.due > t) continue;
        const Msg tmsg = message_now(tm.hwnd, tm.system ? WM_SYSTIMER : WM_TIMER, tm.id, tm.proc);
        if (!filter_ok(tmsg, hwnd, lo, hi)) continue;
        m = tmsg;
        if (remove) tm.due = timer_due(tm.elapse);
        return true;
    }
    for (auto it = q.idle.begin(); it != q.idle.end(); ++it) {  // tell_when_idle
        const Msg im = message_now(*it, 0x60);
        if (!filter_ok(im, hwnd, lo, hi)) continue;
        m = im;
        if (remove) q.idle.erase(it);
        return true;
    }
    return false;
}

// How long until the next timer runs out, of those that did not before `after`.
static u64 timer_wait(Queue& q, u64 max_ms, u64 after = 0) {
    u64 t = now_ms(), due = (q.track_flags & 1) ? q.hover_due : ~0ull;
    for (auto& tm : q.timers)
        if (tm.due > after) due = std::min(due, tm.due);
    if (due == ~0ull) return max_ms;
    return due <= t ? 0 : std::min(due - t, max_ms);
}

// The end of a wait for messages, on a tick of the clock.
struct WaitEnd {
    explicit WaitEnd(u32 ms) : endless(ms == 0xFFFFFFFF), at(std::chrono::steady_clock::now() + std::chrono::milliseconds(endless ? 0 : ms)) {
        if (ms) at = on_tick(at);
    }
    u64 left() const {  // in ns; 0: it is over
        const i64 ns = endless ? kLongest : std::chrono::nanoseconds(at - std::chrono::steady_clock::now()).count();
        return static_cast<u64>(std::clamp<i64>(ns, 0, kLongest));
    }
    static constexpr i64 kLongest = 1'000'000'000;
    bool endless;
    std::chrono::steady_clock::time_point at;
};

bool hung(const Queue& q) {
    const u64 looked = q.looked;  // read once, before the time: its thread may look again just now
    return now_ms() > looked + 5000;
}

void wait_for_message(Queue& q, u64 max_ms, u64 after) {
    q.looked = now_ms();
    if (q.wake) return;
    u64 ms = timer_wait(q, max_ms, after);
    if (!ms) return;
    if (std::exchange(q.arranges, false)) {  // see resize_screen
        display().not_before = 0;
        display().ev.notify_all();
    }
    u32 seen = q.ev.seq.load();
    u32 depth = user_unlock_all();
    q.ev.wait(seen, ms);
    user_relock(depth);
}

bool wait_for_mouse(Queue& q, u32 seen, u64 max_ms) {
    q.looked = now_ms();
    if (q.ev.seq.load() == seen && !(mouse_keys() & 0x13)) return false;  // MK_LBUTTON, MK_RBUTTON, MK_MBUTTON
    const u32 depth = user_unlock_all();
    q.ev.wait(seen, max_ms);
    user_relock(depth);
    return true;
}

// ---- the message pump hook ----------------------------------------------------------------
// DirectUI brings work from other threads to a window's thread inside its message loop. For that it
// registers a hook: user32 then calls it in place of the services below, those that user32 does not
// look at itself through a callback from here. The hook does its work and calls the "real" ones.

constexpr u64 kMsgSize = 0x30;

static bool pump_hooked(const Queue& q) { return q.cti && *gp<i32>(q.cti + cti::cPumpHooks) > 0; }

NTSYS(NtUserDoInitMessagePumpHook) {
    Queue& q = queue_of(w32(c).tid);
    sync_cti(c, q);
    if (q.cti) ++*gp<i32>(q.cti + cti::cPumpHooks);
    return q.cti != 0;
}
NTSYS(NtUserDoUninitMessagePumpHook) {
    Queue& q = queue_of(w32(c).tid);
    if (pump_hooked(q)) --*gp<i32>(q.cti + cti::cPumpHooks);
    return 1;
}

static u64 get_message(Call& c, u64 msg, u64 hwnd, u32 lo, u32 hi) {
    Queue& q = queue_of(w32(c).tid);
    if (hwnd && static_cast<i32>(hwnd) != -1 && !window(hwnd)) {
        set_last_error(c, 1400);
        return static_cast<u64>(-1);
    }
    Msg m;
    u64 before;
    while (before = now_ms(), !next_message(c, q, hwnd, lo, hi, true, m, true)) {
        sync_cti(c, q);
        // With a filter, what it leaves in the queue must not keep us spinning.
        if (lo || hi || hwnd) q.wake = 0;
        call_hooks(c, WH_FOREGROUNDIDLE, 0, 0, 0);
        wait_for_message(q, 500, lo || hi || hwnd ? before : 0);
    }
    q.last = m;
    if (!m.pointer_delivery && !m.told) forget_pointer_sample();
    PN_TRACE("    message %x (%llx, %llx) for %llx", m.message, (unsigned long long)m.wParam, (unsigned long long)m.lParam,
             (unsigned long long)m.hwnd);
    write_msg(msg, m);
    if (!of_pointer(m)) call_hooks(c, WH_GETMESSAGE, 0, 1 /*PM_REMOVE*/, msg);  // may change it
    sync_cti(c, q);
    return *gp<u32>(msg + 8) == WM_QUIT ? 0 : 1;
}

static u64 peek_message(Call& c, u64 msg, u64 hwnd, u32 lo, u32 hi, u32 flags) {
    Queue& q = queue_of(w32(c).tid);
    Msg m;
    if (!next_message(c, q, hwnd, lo, hi, (flags & 1) != 0, m, true)) {
        sync_cti(c, q);
        return 0;
    }
    if (flags & 1) {
        q.last = m;
        if (!m.pointer_delivery && !m.told) forget_pointer_sample();
    }
    PN_TRACE("    message %x (%llx, %llx) for %llx", m.message, (unsigned long long)m.wParam, (unsigned long long)m.lParam,
             (unsigned long long)m.hwnd);
    write_msg(msg, m);
    if (!of_pointer(m)) call_hooks(c, WH_GETMESSAGE, 0, flags & 1, msg);
    sync_cti(c, q);
    return 1;
}

// The hook's answer comes with the message it found, where user32's part keeps it.
static bool hooked_message(Call& c, u64 msg, u64 hwnd, u32 lo, u32 hi, u32 flags, bool wait, u64& result) {
    if (!pump_hooked(queue_of(w32(c).tid))) return false;
    struct {
        u64 hwnd;
        u32 lo, hi, flags, wait;
    } in{hwnd, lo, hi, flags, wait};
    std::vector<u8> out;
    if (!nt_success(user_callback(c, CB_ClientGetMessageMPH, &in, sizeof in, &out)) || out.size() < 0x18) return false;
    i64 r;
    u64 size, at;
    std::memcpy(&r, out.data(), 8);
    std::memcpy(&size, out.data() + 8, 8);
    std::memcpy(&at, out.data() + 16, 8);
    result = static_cast<u64>(r);
    if (msg && at && size >= kMsgSize && (r > 0 || wait)) std::memcpy(gp<void>(msg), gp<void>(at), kMsgSize);
    return true;
}

// NtUserGetMessage(MSG*, hwnd, min, max) -> 0 for WM_QUIT, else 1
NTSYS(NtUserGetMessage) {
    u64 r;
    if (hooked_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3), 1, true, r)) return r;
    return get_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3));
}

// NtUserPeekMessage(MSG*, hwnd, min, max, flags) -> TRUE if a message was found
NTSYS(NtUserPeekMessage) {
    u64 r;
    if (hooked_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3), c.arg32(4), false, r)) return r;
    return peek_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3), c.arg32(4));
}

// NtUserRealInternalGetMessage(MSG*, hwnd, min, max, flags, wait)
NTSYS(NtUserRealInternalGetMessage) {
    if (c.arg32(5)) return get_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3));
    return peek_message(c, c.arg(0), c.arg(1), c.arg32(2), c.arg32(3), c.arg32(4));
}

NTSYS(NtUserReplyMessage) { return reply_message(c, c.arg(0)); }

// NtUserWaitMessage()
NTSYS(NtUserWaitMessage) {
    Queue& q = queue_of(w32(c).tid);
    if (pump_hooked(q)) {
        const u32 in[2] = {0x5CFF /*QS_ALLINPUT and pointers*/, 0xFFFFFFFF};
        std::vector<u8> out;
        if (nt_success(user_callback(c, CB_ClientWaitMessageExMPH, in, sizeof in, &out)) && out.size() >= 4)
            return *reinterpret_cast<u32*>(out.data());
    }
    Msg m;
    while (!next_message(c, q, 0, 0, 0, false, m)) wait_for_message(q);
    sync_cti(c, q);
    return 1;
}

// NtUserRealWaitMessageEx(wake mask, ms)
NTSYS(NtUserRealWaitMessageEx) {
    Queue& q = queue_of(w32(c).tid);
    const u32 mask = c.arg32(0), ms = c.arg32(1);
    const WaitEnd end(ms);
    for (;;) {
        u32 seen = q.ev.seq.load();
        receive_sent(c, q);
        if (queue_bits(q) & mask) break;
        u64 wait = end.left();
        if (!wait) return 0;
        q.looked = now_ms();
        if (mask & QS_TIMER) wait = std::min(wait, timer_wait(q, 1000) * 1000000);
        u32 depth = user_unlock_all();
        if (wait) q.ev.wait_ns(seen, wait);
        user_relock(depth);
    }
    sync_cti(c, q);
    return 1;
}

// NtUserGetQueueStatus(flags) -> LOWORD: come since last asked; HIWORD: there now
NTSYS(NtUserGetQueueStatus) {
    Queue& q = queue_of(w32(c).tid);
    u32 now = queue_bits(q), fl = c.arg32(0), fresh = fresh_bits(q);
    looked_at(q, fl);
    return ((now & fl) << 16) | (fresh & fl);
}
NTSYS(NtUserGetQueueStatusReadonly) {
    Queue& q = queue_of(w32(c).tid);
    u32 now = queue_bits(q), fl = c.arg32(0);
    return ((now & fl) << 16) | (fresh_bits(q) & fl);
}

// NtUserMsgWaitForMultipleObjectsEx(count, handles, ms, wake mask, flags)
NTSYS(NtUserMsgWaitForMultipleObjectsEx) {
    Queue& q = queue_of(w32(c).tid);
    u32 n = c.arg32(0), ms = c.arg32(2), mask = c.arg32(3), flags = c.arg32(4);
    if (n > 63) return 0xFFFFFFFF;
    const u64* hs = c.arg(1) ? gp<u64>(c.arg(1)) : nullptr;
    std::vector<std::shared_ptr<Object>> objs;
    if (n && (!hs || !resolve_wait_objects(hs, n, objs))) return 0xFFFFFFFF;
    const bool wait_all = (flags & 1) != 0, alertable = (flags & 2) != 0;
    const WaitEnd end(ms);
    std::optional<ObjectWakeup> listen;
    std::optional<MessageWait> one;
    if (n && !wait_all) one.emplace(c, objs, &q.ev.seq);
    if ((n && wait_all) || alertable) listen.emplace(&q.ev.seq, n && wait_all ? &objs : nullptr, alertable ? c.th : nullptr);
    static const std::vector<std::shared_ptr<Object>> kNone;
    // A message that another thread sends ends the wait, too, though it is answered here. The shell's thread that is told which
    // folders the desktop and Explorer show starts to watch them only then.
    u32 sent = 0;
    for (;;) {
        u32 seen = q.ev.seq.load();
        if (receive_sent(c, q)) sent = QS_SENDMESSAGE;
        u32 have = ((flags & 4 /*MWMO_INPUTAVAILABLE*/) ? queue_bits(q) : fresh_bits(q)) | sent;
        bool input = (have & mask) != 0;
        if (n && !(wait_all && !input)) {
            NTSTATUS r = one ? one->poll(c, alertable) : poll_objects(c, objs, wait_all, alertable);
            if (r != st::TIMEOUT) return r;
        } else if (alertable) {
            NTSTATUS r = poll_objects(c, kNone, false, true);
            if (r != st::TIMEOUT) return r;
        }
        // What is there stays new until somebody asks for messages: Lazarus' programs wait, and then ask by a second wait
        // whether there is something to fetch.
        if (input && !(wait_all && n)) return one ? one->end(n) : n;
        u64 wait = end.left();
        if (!wait) return one ? one->end(258) : 258;
        if (mask & QS_TIMER) wait = std::min(wait, timer_wait(q, 1000, (flags & 4) ? 0 : q.timers_seen) * 1000000);
        u32 depth = user_unlock_all();
        if (wait) q.ev.wait_ns(seen, wait);
        user_relock(depth);
    }
}

// NtUserWaitForInputIdle(hprocess, ms, ...): 0, it is idle
NTSYS(NtUserWaitForInputIdle) { return 0; }

// Messages that only work while their sender waits, as what they point at is the sender's. Windows refuses to post them, to any
// window and with any parameters (ERROR_MESSAGE_SYNC_ONLY).
bool needs_its_sender(u32 msg) {
    static constexpr u16 kRanges[][2] = {
        {0x01, 0x01}, {0x0C, 0x0E}, {0x14, 0x14}, {0x1A, 0x1B}, {0x24, 0x24}, {0x27, 0x27}, {0x2B, 0x2D}, {0x31, 0x31}, {0x38, 0x39}, {0x46, 0x47},
        {0x49, 0x4A}, {0x53, 0x53}, {0x59, 0x5A}, {0x70, 0x70}, {0x7C, 0x7D}, {0x81, 0x81}, {0x83, 0x83}, {0x85, 0x85}, {0x87, 0x87}, {0x8B, 0x8C},
        {0x90, 0x95}, {0xB0, 0xB0}, {0xB2, 0xB4}, {0xC2, 0xC2}, {0xC4, 0xC4}, {0xCB, 0xCB}, {0xE3, 0xE3}, {0xE9, 0xEB}, {0x108, 0x108},
        {0x10A, 0x10A}, {0x110, 0x110}, {0x11A, 0x11A}, {0x11C, 0x11C}, {0x124, 0x124}, {0x132, 0x138}, {0x140, 0x140}, {0x143, 0x143},
        {0x148, 0x14A}, {0x14C, 0x14D}, {0x152, 0x152}, {0x158, 0x158}, {0x164, 0x164}, {0x180, 0x181}, {0x189, 0x18A}, {0x18C, 0x18C},
        {0x18F, 0x18F}, {0x191, 0x192}, {0x196, 0x196}, {0x198, 0x198}, {0x1A2, 0x1A2}, {0x1AA, 0x1AD}, {0x1B2, 0x1B2}, {0x1EB, 0x1EB},
        {0x210, 0x210}, {0x213, 0x214}, {0x216, 0x216}, {0x220, 0x220}, {0x229, 0x22B}, {0x22D, 0x22F}, {0x24D, 0x24D}, {0x281, 0x281},
        {0x283, 0x283}, {0x288, 0x288}, {0x2E0, 0x2E5}, {0x2FA, 0x2FA}, {0x309, 0x309}, {0x30B, 0x30C}, {0x314, 0x314}, {0x33F, 0x33F},
    };
    for (auto& r : kRanges)
        if (msg <= r[1]) return msg >= r[0];
    return false;
}
// WM_USER and WM_APP messages mean something else to each window. Windows says that it has sent them to all, and nobody gets them.
bool means_its_own(u32 msg) { return msg >= 0x400 && msg < 0xC000; }

static void post_to_all(u32 msg, u64 wp, u64 lp) {
    for (Window* w = desktop()->first_child(); w; w = w->next())
        post_message(w, msg, wp, lp);
}
void tell_of_devices() {
    if (!session_has(SLOT_WINDOWS)) return;
    UserGuard g;
    post_to_all(0x219 /*WM_DEVICECHANGE*/, 7 /*DBT_DEVNODES_CHANGED*/, 0);
}

// NtUserPostMessage(hwnd, msg, wParam, lParam)
NTSYS(NtUserPostMessage) {
    u64 h = c.arg(0);
    if (needs_its_sender(c.arg32(1))) {
        set_last_error(c, 1159);  // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    if (h == 0xFFFF) {  // HWND_BROADCAST
        if (c.arg32(1) == 0x1A /*WM_SETTINGCHANGE*/) look_at_transparency();
        if (!means_its_own(c.arg32(1))) post_to_all(c.arg32(1), c.arg(2), c.arg(3));
        return 1;
    }
    if (!h) {
        post_thread_message(w32(c).tid, c.arg32(1), c.arg(2), c.arg(3));
        return 1;
    }
    Window* w = window(h);
    if (!w) {
        set_last_error(c, 1400);
        return 0;
    }
    post_message(w, c.arg32(1), c.arg(2), c.arg(3));
    return 1;
}

void tell_when_idle(u64 h) {
    UserGuard g;
    Window* w = window(h);
    if (!w) return;
    Queue& q = queue_of(w->tid);
    if (std::find(q.idle.begin(), q.idle.end(), w->hwnd) == q.idle.end()) q.idle.push_back(w->hwnd);
    q.notify(QS_SENDMESSAGE);
}
// NtUserScheduleDispatchNotification(window): CoreMessaging has work that can wait. 2: the window will be told.
NTSYS(NtUserScheduleDispatchNotification) {
    tell_when_idle(c.arg(0));
    return 2;
}

// NtUserPostThreadMessage(tid, msg, wParam, lParam)
NTSYS(NtUserPostThreadMessage) {
    if (needs_its_sender(c.arg32(1))) {
        set_last_error(c, 1159);  // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    if (!find_queue(c.arg32(0))) {
        set_last_error(c, 1444);  // ERROR_INVALID_THREAD_ID
        return 0;
    }
    post_thread_message(c.arg32(0), c.arg32(1), c.arg(2), c.arg(3));
    return 1;
}

void post_quit(Call& c, i32 code) {
    Queue& q = queue_of(w32(c).tid);
    q.quit = true;
    q.exit_code = code;
    q.notify(QS_POSTMESSAGE);
}
NTSYS(NtUserPostQuitMessage) {
    post_quit(c, static_cast<i32>(c.arg32(0)));
    return 1;
}

// ---- timers -------------------------------------------------------------------------------

static u64 set_timer(Queue& q, u64 hwnd, u64 id, u64 proc, u32 elapse, bool system) {
    elapse = std::max<u32>(elapse, 10);
    if (elapse > 0x7FFFFFFF) elapse = 10;
    for (auto& tm : q.timers) {
        if (tm.hwnd == hwnd && tm.id == id && tm.system == system) {
            tm.elapse = elapse;
            tm.proc = proc;
            tm.due = timer_due(elapse);
            return id ? id : 1;
        }
    }
    q.timers.push_back(Timer{hwnd, id, proc, elapse, timer_due(elapse), system});
    q.ev.notify_all();
    return id ? id : 1;
}

static u64 kill_timer(Queue& q, u64 hwnd, u64 id, bool system) {
    return std::erase_if(q.timers, [&](const Timer& t) { return t.hwnd == hwnd && t.id == id && t.system == system; })
               ? 1 : 0;
}

// NtUserSetTimer(hwnd, id, elapse, proc, tolerance) -> id
NTSYS(NtUserSetTimer) {
    u64 hwnd = c.arg(0), id = c.arg(1);
    Window* w = hwnd ? window(hwnd) : nullptr;
    if (hwnd && !w) return 0;
    Queue& q = queue_of(w ? w->tid : w32(c).tid);
    if (!hwnd) {
        bool known = false;
        for (auto& t : q.timers) known = known || (!t.hwnd && t.id == id && !t.system);
        if (!known) id = ++queues().next_timer;
    }
    return set_timer(q, w ? w->hwnd : 0, id, c.arg(3), c.arg32(2), false);
}

NTSYS(NtUserKillTimer) {
    Window* w = c.arg(0) ? window(c.arg(0)) : nullptr;
    return kill_timer(queue_of(w ? w->tid : w32(c).tid), c.arg(0), c.arg(1), false);
}

NTSYS(NtUserSetSystemTimer) {
    Window* w = window(c.arg(0));
    return w ? set_timer(queue_of(w->tid), w->hwnd, c.arg(1), c.arg(3), c.arg32(2), true) : 0;
}

NTSYS(NtUserKillSystemTimer) {
    Window* w = window(c.arg(0));
    return w ? kill_timer(queue_of(w->tid), w->hwnd, c.arg(1), true) : 0;
}

NTSYS(NtUserValidateTimerCallback) { return 1; }

// ---- focus and activation -----------------------------------------------------------------

u64 thread_state(Call& c, u32 what) {
    W32Thread& t = w32(c);
    Queue& q = queue_of(t.tid);
    switch (what) {
    case 0: return q.focus;          // focus window
    case 1: return q.active;         // active window
    case 2: return q.capture;        // capture window
    case 5: return !q.input.empty(); // GetInputState
    case 7: return q.last.extra;     // GetMessageExtraInfo
    case 8:                          // InSendMessageEx
        for (auto it = q.handling.rbegin(); it != q.handling.rend(); ++it) {
            if ((*it)->kind == Sent::Send) return (*it)->replied ? 9 : 1;  // ISMEX_SEND, ISMEX_REPLIED
            if ((*it)->kind == Sent::Notify) return 2;    // ISMEX_NOTIFY
            if ((*it)->kind == Sent::Callback) return 4;  // ISMEX_CALLBACK
        }
        return 0;
    case 9: return q.last.time;      // GetMessageTime
    case 14: return t.tid;           // THREADINFO
    default: return 0;
    }
}

u32 foreground_thread() { return input_state().foreground; }

void set_capture(Queue& q, u64 hwnd) {
    Input& in = input_state();
    if (q.capture && in.capture == q.capture) in.capture = 0;
    q.capture = hwnd;
    if (hwnd) in.capture = hwnd;
}

// Windows tells the window that loses the mouse, also when Windows itself takes it: to move the window, for a menu, or because the
// window is disabled. A program that does not hear of it believes that it still has the mouse. Edge gave none of it to its pages then.
void change_capture(Call& c, Queue& q, u64 hwnd) {
    const u64 old = q.capture;
    set_capture(q, hwnd);
    if (Window* o = window(old); o && old != q.capture) send_message(c, o, 0x215 /*WM_CAPTURECHANGED*/, 0, q.capture);
}

NTSYS(NtUserSetCapture) {
    Queue& q = queue_of(w32(c).tid);
    Window* w = c.arg(0) ? window(c.arg(0)) : nullptr;
    if (c.arg(0) && (!w || w->tid != q.tid)) return 0;
    const u64 old = q.capture;
    if (w && old == w->hwnd) send_message(c, w, 0x215 /*WM_CAPTURECHANGED*/, 0, old);  // also who has it already hears of it
    else change_capture(c, q, w ? w->hwnd : 0);
    return old;
}
NTSYS(NtUserReleaseCapture) {
    change_capture(c, queue_of(w32(c).tid), 0);
    return 1;
}

// The windows of one tree share the focus, also where they are of several threads, as a browser's page is in the window of
// the program that shows it: the thread of the top one, which gets the keys, knows it, and so does the one that has it.
static void store_focus(Queue& q, u64 hwnd) {
    q.focus = hwnd;
    if (q.cti) *gp<u64>(q.cti + cti::hwndFocus) = hwnd;
}

void set_focus(Call& c, Window* w) {
    Queue& me = queue_of(w32(c).tid);
    Window* in = w ? w : window(me.focus);
    Window* top = in ? in->top() : nullptr;
    Queue& q = top && top->tid ? queue_of(top->tid) : me;
    const u64 old = q.focus, h = w ? w->hwnd : 0;
    Queue* its = w ? &queue_of(w->tid) : nullptr;
    const u64 left = its && its->focus != old ? its->focus : 0;  // it had the focus in another tree
    if (old == h && !left) return;
    if (h && (call_hooks(c, WH_CBT, HCBT_SETFOCUS, h, old) || w->dead)) return;
    if (Window* o = window(old))
        if (Queue* oq = find_queue(o->tid); oq && oq->focus == old) store_focus(*oq, 0);
    store_focus(q, h);
    if (its) store_focus(*its, h);
    sync_cti(c, me);
    if (Window* o = window(left)) send_message(c, o, 0x08 /*WM_KILLFOCUS*/, h, 0);
    if (Window* o = window(old); o && old != h) send_message(c, o, 0x08 /*WM_KILLFOCUS*/, h, 0);
    if (q.focus != h) return;  // the focus moved again meanwhile
    if (w && !w->dead) send_message(c, w, 0x07 /*WM_SETFOCUS*/, window(old) ? old : 0, 0);
    if (h) window_event(EVENT_FOCUS, h, -4 /*OBJID_CLIENT*/);
}

void deactivate(Call& c, Queue& q, u64 by) {
    // A thread that was busy may have come back to the front before it hears of this. Its window has been told of that already, and would
    // take this for the newer state.
    if (foreground_thread() == q.tid) return;
    u64 old = q.active;
    if (Window* o = window(old)) {
        send_message(c, o, 0x86 /*WM_NCACTIVATE*/, 0, by);
        if (!o->dead) send_message(c, o, 0x06 /*WM_ACTIVATE*/, 0, by);
        Window* n = window(by);
        if (!o->dead && (!n || n->pid != o->pid)) send_message(c, o, 0x1C /*WM_ACTIVATEAPP*/, 0, n ? n->tid : 0);
    }
    if (foreground_thread() == q.tid) return;  // came back meanwhile
    if (q.active == old) q.active = 0;
    publish_foreground();
    set_focus(c, nullptr);
    sync_cti(c, q);
}

void activate(Call* c, Window* w, bool mouse) {
    if (!w || w->dead) return;
    w = w->top();
    if (w->server_proc) return;
    Queue& q = queue_of(w->tid);
    if (!c || w->tid != self(*c)) {
        push_sent(q, Sent::Activate, w->hwnd, 0, 0, 0);
        return;
    }
    Input& in = input_state();
    u64 h = w->hwnd, old = q.active;
    u32 before = in.foreground;
    if (old == h && before == q.tid) {
        raise_window(w);
        return;
    }
    if (hooked(*c, WH_CBT)) {
        struct { u32 mouse, pad; u64 active; } a{mouse, 0, old};
        if (call_hooks(*c, WH_CBT, HCBT_ACTIVATE, h, reinterpret_cast<u64>(&a)) || w->dead) return;
    }
    in.foreground = q.tid;
    if (before != q.tid) in.clip_tid = 0;  // its program may set it anew when it hears of this
    publish_foreground();
    window_event(EVENT_FOREGROUND, w->hwnd);
    shell_event(kShellActivated, w);
    u32 other_pid = 0;
    if (before != q.tid)
        if (Queue* b = find_queue(before)) {
            other_pid = b->pid;
            push_sent(*b, Sent::Deactivate, 0, 0, h, 0);
        }
    if (Window* o = window(old); o && old != h) {
        send_message(*c, o, 0x86 /*WM_NCACTIVATE*/, 0, h);
        if (!o->dead) send_message(*c, o, 0x06 /*WM_ACTIVATE*/, 0, h);
        if (w->dead) return;
    }
    q.active = h;
    publish_foreground();
    raise_window(w);
    sync_cti(*c, q);
    if (before != q.tid && other_pid != q.pid) send_message(*c, w, 0x1C /*WM_ACTIVATEAPP*/, 1, before);
    if (!w->dead) send_message(*c, w, 0x86, 1, old);
    if (!w->dead) send_message(*c, w, 0x06, (mouse ? 2 : 1) | ((w->style() & WS_MINIMIZE) ? 0x10000 : 0), old);
    if (q.active == h && !w->dead) {
        Window* f = window(q.focus);
        if ((!f || f->top() != w) && !(w->style() & WS_MINIMIZE)) set_focus(*c, w);
    }
    sync_cti(*c, q);
}

// NtUserSetFocus(hwnd) -> previous focus
NTSYS(NtUserSetFocus) {
    Queue& q = queue_of(w32(c).tid);
    u64 old = q.focus, h = c.arg(0);
    Window* w = h ? window(h) : nullptr;
    if (h && (!w || (w->tid != q.tid && w->top()->tid != q.tid) || !enabled(w))) return 0;
    if (w) {
        Window* t = w->top();
        if (queue_of(t->tid).active != t->hwnd && t->top_level() && !(t->style() & WS_MINIMIZE)) {
            activate(&c, t);
            if (w->dead) return 0;
        }
    }
    set_focus(c, w);
    return old;
}

// NtUserSetActiveWindow(hwnd) -> previous active window
NTSYS(NtUserSetActiveWindow) {
    Queue& q = queue_of(w32(c).tid);
    u64 old = q.active;
    Window* w = window(c.arg(0));
    if (!w || w->tid != q.tid) return 0;
    activate(&c, w);
    return old;
}

// NtUserZapActiveAndFocus(): the thread has neither an active window nor the focus any more
NTSYS(NtUserZapActiveAndFocus) {
    Queue& q = queue_of(w32(c).tid);
    if (q.focus) set_focus(c, nullptr);
    if (Window* w = window(q.active)) {
        q.active = 0;
        send_message(c, w, 0x86 /*WM_NCACTIVATE*/, 0, 0);
        if (!w->dead) send_message(c, w, 0x06 /*WM_ACTIVATE*/, 0, 0);
        publish_foreground();
        sync_cti(c, q);
    }
    return 1;
}

NTSYS(NtUserGetForegroundWindow) { return *gp<u64>(server_info() + srv::ForegroundWindow); }

NTSYS(NtUserSetForegroundWindow) {
    Window* w = window(c.arg(0));
    if (!w) return 0;
    activate(&c, w);
    return 1;
}
NTSYS(NtUserSwitchToThisWindow) {
    Window* w = window(c.arg(0));
    if (!w) return 0;
    if (w->style() & WS_MINIMIZE) post_message(w, 0x112, 0xF120, 0);
    activate(&c, w);
    return 1;
}
NTSYS(NtUserAllowSetForegroundWindow) { return 1; }
NTSYS(NtUserLockSetForegroundWindow) { return 1; }
NTSYS(NtUserAttachThreadInput) { return 1; }

// NtUserGetGUIThreadInfo(tid, GUITHREADINFO*): {cbSize, flags, active@8, focus, capture,
// menuOwner, moveSize, caret@0x30, rcCaret@0x38}
NTSYS(NtUserGetGUIThreadInfo) {
    Queue* q = find_queue(c.arg32(0) ? c.arg32(0) : foreground_thread());
    u64 p = c.arg(1);
    if (!q || !p) return 0;
    *gp<u32>(p + 4) = 0;
    gp<u64>(p + 8)[0] = q->active;
    gp<u64>(p + 8)[1] = q->focus;
    gp<u64>(p + 8)[2] = q->capture;
    gp<u64>(p + 8)[3] = q->menu_owner;
    gp<u64>(p + 8)[4] = q->move_size;
    gp<u64>(p + 8)[5] = 0;
    *gp<Rect>(p + 0x38) = Rect{};
    return 1;
}

// NtUserTrackMouseEvent(TRACKMOUSEEVENT* {cbSize, dwFlags, hwndTrack, dwHoverTime})
NTSYS(NtUserTrackMouseEvent) {
    u64 p = c.arg(0);
    if (!p) return 0;
    Queue& q = queue_of(w32(c).tid);
    u32 fl = *gp<u32>(p + 4);
    if (fl & 0x40000000) {  // TME_QUERY
        *gp<u32>(p + 4) = q.track_flags;
        *gp<u64>(p + 8) = q.track_hwnd;
        *gp<u32>(p + 0x10) = q.hover_time;
        return 1;
    }
    Window* w = window(*gp<u64>(p + 8));
    if (!w) return 0;
    if (fl & 0x80000000) {  // TME_CANCEL
        if (q.track_hwnd == w->hwnd) q.track_flags &= ~fl;
        return 1;
    }
    q.track_hwnd = w->hwnd;
    q.track_flags = fl & 0x13;
    q.hover_time = *gp<u32>(p + 0x10);
    if (!q.hover_time || q.hover_time == 0xFFFFFFFF) q.hover_time = mouse_hover_time();
    q.hover_due = now_ms() + q.hover_time;
    return 1;
}

NTSYS(NtUserGetMessagePos) {
    Queue& q = queue_of(w32(c).tid);
    return (u32(q.last.x) & 0xFFFF) | ((u32(q.last.y) & 0xFFFF) << 16);
}

// ---- dispatch -----------------------------------------------------------------------------

u64 dispatch(Call& c, const Msg& m) {
    Window* w = window(m.hwnd);
    // A TIMERPROC is called instead of the window's procedure, and needs no window. In a program's own loop user32 does this,
    // but not in ours, while a menu is open or a window is moved.
    if (m.message == WM_TIMER && m.lParam && (w || !m.hwnd)) return call_client_proc(c, w, m.lParam, false, WM_TIMER, m.wParam, tick_count());
    if (!w) return 0;
    u64 r = send_message(c, w, m.message, m.wParam, m.lParam);
    if (m.message == WM_PAINT && !w->dead) {
        // A window that does not paint must not be asked again and again.
        w->set_update(Rect{});
        w->erase = false;
    }
    return r;
}

// NtUserDispatchMessage(MSG*) -> the window procedure's result. MSG {hwnd, message u32 @8,
// wParam @0x10, lParam @0x18, time @0x20, pt @0x24}
NTSYS(NtUserDispatchMessage) {
    u64 m = c.arg(0);
    if (!m) return 0;
    return dispatch(c, Msg{*gp<u64>(m), *gp<u32>(m + 8), *gp<u64>(m + 0x10), *gp<u64>(m + 0x18)});
}

}  // namespace pn::win32k
