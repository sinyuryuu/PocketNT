#include "debug.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../boot.hpp"
#include "../fs.hpp"
#include "../log.hpp"
#include "../object.hpp"
#include "../syscall.hpp"
#include "../thread.hpp"
#include "../vm.hpp"
#include "../image.hpp"
#include "../win32k/session.hpp"

namespace pn {

namespace {

std::mutex g_dbg_obj_mu;
std::unordered_map<u64, std::weak_ptr<DebugObject>> g_dbg_objects;

std::mutex g_modules_mu;
std::vector<MappedModule> g_modules;

std::atomic<bool> g_debugs{false};  // this process has made a debug object

struct DebugWaiter {
    u64 tid = 0;
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    NTSTATUS status = 0;
};

std::mutex g_waiters_mu;
std::unordered_map<u64, std::shared_ptr<DebugWaiter>> g_waiters;

void register_waiter(const std::shared_ptr<DebugWaiter>& w) {
    std::lock_guard lk(g_waiters_mu);
    g_waiters[w->tid] = w;
}

void unregister_waiter(u64 tid) {
    std::lock_guard lk(g_waiters_mu);
    g_waiters.erase(tid);
}

void wake_waiter(u64 tid, NTSTATUS status) {
    std::shared_ptr<DebugWaiter> w;
    {
        std::lock_guard lk(g_waiters_mu);
        auto it = g_waiters.find(tid);
        if (it != g_waiters.end()) w = it->second;
    }
    if (w) {
        std::lock_guard lk(w->mu);
        w->status = status;
        w->done = true;
        w->cv.notify_all();
    }
}

void wake_all_waiters(NTSTATUS status) {
    std::vector<std::shared_ptr<DebugWaiter>> all;
    {
        std::lock_guard lk(g_waiters_mu);
        for (auto& [_, w] : g_waiters) all.push_back(w);
    }
    for (auto& w : all) {
        std::lock_guard lk(w->mu);
        w->status = status;
        w->done = true;
        w->cv.notify_all();
    }
}

}  // namespace

u64 open_debugger_file(const std::u16string& nt_path) {
    if (nt_path.empty()) return 0;
    ResolvedPath rp;
    if (!nt_success(resolve_nt_path(nt_path, rp)) || !rp.exists) return 0;
    int fd = ::open(rp.host.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    auto f = std::make_shared<File>();
    f->fd = fd;
    f->dev = Device::Disk;
    f->host_path = rp.host;
    f->nt_path = nt_path;
    f->access = 0x1200A9;
    return handles().insert(f, 0x1200A9);  // FILE_GENERIC_READ | FILE_EXECUTE (ProcessImageFileMapping)
}

DebugObject::DebugObject(u32 f) : Object(ObjType::DebugObject) {
    static std::atomic<u64> s_id{1};
    id = s_id.fetch_add(1);
    kill_on_close = (f & DEBUG_KILL_ON_CLOSE) != 0;
    g_debugs = true;
}

DebuggerLink debugger_of(const Process& p) {
    if (const ke::Cell* c = p.cell) return {c->debug_host_pid, c->debug_object_id};
    return {p.debug_host_pid, p.debug_object_id};
}

void set_debugger(Process& p, DebuggerLink link, bool kill) {
    p.debug_host_pid = link.host;
    p.debug_object_id = link.object;
    if (!p.cell) return;
    ke::Guard g;
    p.cell->debug_host_pid = link.host;
    p.cell->debug_object_id = link.object;
    p.cell->debug_kill = kill;
}

static void let_go(u64 pid) {
    auto p = ke::open_process(pid);
    if (!p || !p->remote) return;
    set_debugger(*p, {}, false);
    ke::Message in, out;
    in.op = RpcOp::DebugDetach;
    ke::call(p->host_pid, in, out);
}

DebugObject::~DebugObject() {
    {
        std::lock_guard lk(g_dbg_obj_mu);
        g_dbg_objects.erase(id);
    }
    for (u64 pid : attached) {
        if (!kill_on_close) {
            let_go(pid);
        } else if (auto p = ke::open_process(pid); p && p->remote) {
            set_debugger(*p, {}, false);
            end_remote(*p, 0xC0000354);  // STATUS_DEBUGGER_INACTIVE
        }
    }
}

// The first event of a process that has none with the debugger.
std::deque<DebugEvent>::const_iterator DebugObject::next() const {
    auto it = events.begin();
    while (it != events.end() && in_flight.count(it->pid)) ++it;
    return it;
}

bool DebugObject::signaled(Thread*) const {
    std::lock_guard lk(mu);
    return next() != events.end();
}

// Somebody may take an event now. dbg.mu not held.
static void tell(DebugObject& dbg) {
    dbg.cv.notify_all();
    std::lock_guard lk(wait_mutex());
    wake_object(dbg);
    wake_waiters();
}

// False if nobody will answer it.
static bool queue_event(DebugObject& dbg, DebugEvent ev) {
    {
        std::lock_guard lk(dbg.mu);
        if (ev.state == DbgState::CreateProcess) dbg.attached.insert(ev.pid);  // also one that a debugged process started
        else if (ev.state == DbgState::ExitProcess ? !dbg.attached.erase(ev.pid) : !dbg.attached.count(ev.pid)) return false;
        auto late = dbg.late.find(ev.pid);
        (late != dbg.late.end() ? late->second : dbg.events).push_back(std::move(ev));
    }
    tell(dbg);
    return true;
}

static void answer_event(const DebugEvent& ev, NTSTATUS status) {
    if (!ev.waits_in) return;
    ke::Message in, out;
    in.op = RpcOp::DebugContinue;
    in.a[0] = ev.pid;
    in.a[1] = ev.tid;
    in.a[2] = static_cast<u64>(status);
    ke::call(ev.waits_in, in, out);
}

std::shared_ptr<DebugObject> find_debug_object_by_id(u64 id) {
    if (!id) return nullptr;
    std::lock_guard lk(g_dbg_obj_mu);
    auto it = g_dbg_objects.find(id);
    if (it != g_dbg_objects.end()) return it->second.lock();
    return nullptr;
}

void record_module_load(const std::u16string& path, u64 base, u64 size, u64 entry) {
    std::lock_guard lk(g_modules_mu);
    for (auto& m : g_modules) {
        if (m.base == base) {
            m.path = path;
            m.size = size;
            m.entry_point = entry;
            return;
        }
    }
    g_modules.push_back({path, base, size, entry});
}

bool record_module_unload(u64 base) {
    std::lock_guard lk(g_modules_mu);
    return std::erase_if(g_modules, [&](const MappedModule& m) { return m.base == base; }) > 0;
}

std::vector<MappedModule> get_mapped_modules() {
    std::lock_guard lk(g_modules_mu);
    return g_modules;
}

bool is_process_debugged() { return debugger_of(process()).host != 0; }

// Whether the debugger ended or let go of this process, which then goes on without one, or ends with it.
static bool lost_debugger(DebuggerLink link, DbgState state) {
    auto& p = process();
    bool kill;
    {
        ke::Guard g;
        const DebuggerLink now = debugger_of(p);
        if (now.host && (now.host != link.host || now.object != link.object)) return true;  // another one
        if (now.host && win32k::process_alive(static_cast<u32>(link.host) * 8)) return false;
        kill = p.cell && p.cell->debug_kill;  // who lets go clears it
        set_debugger(p, {}, false);
    }
    if (p.peb) *gp<u8>(p.peb + 2) = 0;
    if (p.peb && g_wow) *gp<u8>(p.peb + kWowPeb + 2) = 0;
    if (kill && state != DbgState::ExitProcess) {
        PN_INFO("[debug] the debugger %d is gone", link.host);
        exit_process(0xC0000354);  // STATUS_DEBUGGER_INACTIVE
    }
    return true;
}

// Only this thread stops: the others of the process go on while the debugger looks at the event (docs/roadmap.md, Known limits).
static bool post_event_and_wait(DbgState state, u64 a4, u64 a5, const std::string& data, ucontext_t* uc, NTSTATUS& continue_status) {
    auto& p = process();
    const DebuggerLink link = debugger_of(p);
    // The thread that serves other processes must not wait here: the debugger's answer comes to that thread.
    if (!link.host || !t_self || t_self->hidden) return false;

    auto waiter = std::make_shared<DebugWaiter>();
    waiter->tid = t_self->tid;
    register_waiter(waiter);
    if (uc) {
        std::lock_guard lk(wait_mutex());
        t_self->halted = uc;
    }

    ke::Message in, out;
    in.op = RpcOp::DebugPostEvent;
    in.a[0] = link.object;
    in.a[1] = static_cast<u64>(state);
    in.a[2] = p.pid;
    in.a[3] = t_self->tid;
    in.a[4] = a4;
    in.a[5] = a5;
    in.data = data;
    bool answered = false;
    if (ke::call(link.host, in, out) && nt_success(out.status)) {
        std::unique_lock lk(waiter->mu);
        while (!waiter->done) {
            if (waiter->cv.wait_for(lk, std::chrono::milliseconds(100)) == std::cv_status::no_timeout) continue;
            lk.unlock();
            // Another thread ends the process: its memory of the session may be gone.
            if (const u64 by = process().exiting.load(); by && by != t_self->tid) for (;;) pause();
            bool ending;
            {
                std::lock_guard wlk(wait_mutex());
                ending = t_self->ending;
            }
            const bool leave = (ending && state != DbgState::ExitThread && state != DbgState::ExitProcess) || lost_debugger(link, state);
            lk.lock();
            if (leave) break;
        }
        answered = waiter->done;
        continue_status = waiter->status;
    } else {
        lost_debugger(link, state);
    }
    unregister_waiter(waiter->tid);

    bool ending;
    {
        std::unique_lock lk(wait_mutex());
        // The debugger may have suspended it meanwhile.
        if (state != DbgState::ExitThread && state != DbgState::ExitProcess)
            while (t_self->suspend_count > 0 && !t_self->ending) wait_cv().wait(lk);
        if (uc) t_self->halted = nullptr;
        if (uc && t_self->set_context) {
            context_to_uc(*t_self->set_context, uc);
            t_self->set_context.reset();
        }
        ending = t_self->ending;
    }
    if (ending && uc) exit_current_thread(t_self->ending_status);
    return answered;
}

void debug_process_gone(DebuggerLink debugger, u64 pid, u64 tid, u32 status) {
    if (!debugger.host) return;
    if (debugger.host == getpid()) {
        if (auto dbg = find_debug_object_by_id(debugger.object)) queue_event(*dbg, {DbgState::ExitProcess, pid, tid, status});
        return;
    }
    ke::Message in, out;
    in.op = RpcOp::DebugPostEvent;
    in.a[0] = debugger.object;
    in.a[1] = static_cast<u64>(DbgState::ExitProcess);
    in.a[2] = pid;
    in.a[3] = tid;
    in.a[4] = status;
    in.a[5] = 1;  // nobody waits for the answer
    ke::call(debugger.host, in, out);
}

void debug_leaving() {
    if (!g_debugs) return;
    std::vector<u64> end;
    {
        ke::Guard g;
        for (const ke::Cell* c : ke::processes())
            if (c->debug_host_pid == getpid() && c->debug_kill) end.push_back(c->pid);
    }
    for (u64 pid : end)
        if (auto p = ke::open_process(pid); p && p->remote) {
            set_debugger(*p, {}, false);
            end_remote(*p, 0xC0000354);  // STATUS_DEBUGGER_INACTIVE
        }
}

bool debug_notify_exception(ucontext_t* uc, const ExceptionRecord& rec, bool first_chance) {
    if (!is_process_debugged()) return false;
    DbgState st = DbgState::Exception;
    if (rec.ExceptionCode == st::BREAKPOINT) st = DbgState::Breakpoint;
    else if (rec.ExceptionCode == st::SINGLE_STEP) st = DbgState::SingleStep;

    std::string data(reinterpret_cast<const char*>(&rec), sizeof(rec));
    NTSTATUS cont = 0;
    if (!post_event_and_wait(st, first_chance ? 1 : 0, rec.ExceptionAddress, data, uc, cont)) return false;

    if (cont == DBG_CONTINUE) return true;  // handled
    if (cont == DBG_TERMINATE_THREAD) exit_current_thread(rec.ExceptionCode);
    if (cont == DBG_TERMINATE_PROCESS) exit_process(rec.ExceptionCode);
    return false;  // not handled, proceed to KiUserExceptionDispatcher
}

void debug_notify_process_create(const std::u16string& path, u64 base, u64 entry) {
    if (!is_process_debugged()) return;
    std::string data(reinterpret_cast<const char*>(path.data()), path.size() * sizeof(char16_t));
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::CreateProcess, base, entry, data, nullptr, cont);
    if (cont == DBG_TERMINATE_PROCESS) exit_process(0);
}

void debug_notify_thread_create(u64 start) {
    if (!is_process_debugged()) return;
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::CreateThread, t_self ? t_self->teb : 0, start, "", nullptr, cont);
    if (cont == DBG_TERMINATE_THREAD) exit_current_thread(0);
    if (cont == DBG_TERMINATE_PROCESS) exit_process(0);
}

void debug_notify_thread_exit(u32 status) {
    if (!is_process_debugged()) return;
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::ExitThread, status, 0, "", nullptr, cont);
}

void debug_notify_module_load(const std::u16string& path, u64 base, u64 size, u64 entry) {
    record_module_load(path, base, size, entry);
    if (!is_process_debugged()) return;
    std::string data(reinterpret_cast<const char*>(path.data()), path.size() * sizeof(char16_t));
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::LoadDll, base, entry, data, nullptr, cont);
    if (cont == DBG_TERMINATE_PROCESS) exit_process(0);
}

void debug_notify_module_unload(u64 base) {
    if (!record_module_unload(base)) return;
    if (!is_process_debugged()) return;
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::UnloadDll, base, 0, "", nullptr, cont);
    if (cont == DBG_TERMINATE_PROCESS) exit_process(0);
}

void debug_notify_process_exit(u32 status) {
    if (!is_process_debugged()) return;
    NTSTATUS cont = 0;
    post_event_and_wait(DbgState::ExitProcess, status, 0, "", nullptr, cont);
}

void handle_debug_rpc(const ke::Message& q, ke::Message& a) {
    switch (q.op) {
        case RpcOp::SuspendThread: {
            u64 tid = q.a[0];
            auto th = find_thread(tid);
            if (!th) {
                a.status = st::INVALID_HANDLE;
                break;
            }
            u32 prev = 0;
            a.status = suspend_thread(*th, prev);
            a.a[0] = prev;
            break;
        }
        case RpcOp::ResumeThread: {
            u64 tid = q.a[0];
            if (tid == process().main_tid && child_wake_resume()) {
                a.a[0] = 1;
                a.status = st::SUCCESS;
                break;
            }
            auto th = find_thread(tid);
            if (!th) {
                a.status = st::INVALID_HANDLE;
                break;
            }
            u32 prev = 0;
            a.status = resume_thread(*th, prev);
            a.a[0] = prev;
            break;
        }
        case RpcOp::GetContextThread: {
            u64 tid = q.a[0];
            auto th = find_thread(tid);
            if (!th) {
                a.status = st::INVALID_HANDLE;
                break;
            }
            Context ctx{};
            ctx.ContextFlags = static_cast<u32>(q.a[1]);
            a.status = thread_context(*th, ctx);
            if (nt_success(a.status)) {
                a.data.assign(reinterpret_cast<const char*>(&ctx), sizeof(ctx));
            }
            break;
        }
        case RpcOp::SetContextThread: {
            u64 tid = q.a[0];
            auto th = find_thread(tid);
            if (!th || q.data.size() < sizeof(Context)) {
                a.status = st::INVALID_PARAMETER;
                break;
            }
            Context ctx{};
            std::memcpy(&ctx, q.data.data(), sizeof(ctx));
            a.status = set_thread_context(*th, ctx);
            break;
        }
        case RpcOp::GetWow64ContextThread: {
            auto th = find_thread(q.a[0]);
            if (!th) { a.status = st::INVALID_HANDLE; break; }
            u8 context[kWow64ContextSize]{};
            const u32 flags = static_cast<u32>(q.a[1]);
            std::memcpy(context, &flags, 4);
            a.status = wow64_thread_context(*th, context);
            if (nt_success(a.status)) a.data.assign(reinterpret_cast<const char*>(context), sizeof context);
            break;
        }
        case RpcOp::SetWow64ContextThread: {
            auto th = find_thread(q.a[0]);
            if (!th) { a.status = st::INVALID_HANDLE; break; }
            if (q.data.size() != kWow64ContextSize) { a.status = st::INFO_LENGTH_MISMATCH; break; }
            a.status = set_wow64_thread_context(*th, reinterpret_cast<const u8*>(q.data.data()));
            break;
        }
        case RpcOp::SuspendProcess: {
            for (auto& th : live_threads()) {
                u32 prev = 0;
                suspend_thread(*th, prev);
            }
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::ResumeProcess: {
            child_wake_resume();
            for (auto& th : live_threads()) {
                u32 prev = 0;
                resume_thread(*th, prev);
            }
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::DebugPostEvent: {  // (debug object, state, process, thread, a4, a5)
            auto dbg = find_debug_object_by_id(q.a[0]);
            DebugEvent ev{static_cast<DbgState>(q.a[1]), q.a[2], q.a[3], q.a[4], q.a[5], q.data};
            if (ev.state != DbgState::ExitProcess || !q.a[5]) ev.waits_in = static_cast<int>(ev.pid / 8);
            if (dbg && ev.state == DbgState::CreateProcess) {  // one that a debugged process started may be new here
                ke::Guard g;
                for (ke::Cell* p : ke::processes())
                    if (p->pid == ev.pid) p->debug_kill = dbg->kill_on_close;
            }
            a.status = dbg && queue_event(*dbg, std::move(ev)) ? st::SUCCESS : st::INVALID_HANDLE;
            break;
        }
        case RpcOp::DebugContinue: {
            u64 tid = q.a[1];
            NTSTATUS status = static_cast<NTSTATUS>(q.a[2]);
            wake_waiter(tid, status);
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::DebugAttach:    // (host process of the debugger, its debug object)
        case RpcOp::DebugDetach: {
            auto& p = process();
            const bool on = q.op == RpcOp::DebugAttach;
            if (on) {  // the cell says so already
                p.debug_host_pid = static_cast<int>(q.a[0]);
                p.debug_object_id = q.a[1];
            } else {
                set_debugger(p, {}, false);
            }
            if (p.peb) *gp<u8>(p.peb + 2) = on;  // BeingDebugged
            if (p.peb && g_wow) *gp<u8>(p.peb + kWowPeb + 2) = on;
            if (!on) wake_all_waiters(DBG_CONTINUE);
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::DebugGetModules: {
            auto mods = get_mapped_modules();
            // Format: count (u32), then for each: base(u64), size(u64), entry(u64), path_chars(u32), path_data(chars)
            u32 count = static_cast<u32>(mods.size());
            a.data.append(reinterpret_cast<const char*>(&count), 4);
            for (auto& m : mods) {
                a.data.append(reinterpret_cast<const char*>(&m.base), 8);
                a.data.append(reinterpret_cast<const char*>(&m.size), 8);
                a.data.append(reinterpret_cast<const char*>(&m.entry_point), 8);
                u32 chars = static_cast<u32>(m.path.size());
                a.data.append(reinterpret_cast<const char*>(&chars), 4);
                if (chars) a.data.append(reinterpret_cast<const char*>(m.path.data()), chars * 2);
            }
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::DebugGetThreads: {
            auto threads = live_threads();
            u32 count = static_cast<u32>(threads.size());
            a.data.append(reinterpret_cast<const char*>(&count), 4);
            for (auto& th : threads) {
                u64 tid = th->tid;
                u64 start = th->start;
                u64 teb = th->teb;
                a.data.append(reinterpret_cast<const char*>(&tid), 8);
                a.data.append(reinterpret_cast<const char*>(&start), 8);
                a.data.append(reinterpret_cast<const char*>(&teb), 8);
            }
            a.status = st::SUCCESS;
            break;
        }
        case RpcOp::FlushInstructionCache: {
            u64 addr = q.a[0];
            u64 len = q.a[1];
            if (addr && len && AddressSpace::get().readable(addr, len)) {
                __builtin___clear_cache(gp<char>(addr), gp<char>(addr + len));
            }
            a.status = st::SUCCESS;
            break;
        }
        default: a.status = st::NOT_IMPLEMENTED; break;
    }
}

// ---- Syscalls -------------------------------------------------------------------------------

NTSYS(NtCreateDebugObject) {
    u64 handle_out = c.arg(0);
    u32 access = c.arg32(1);
    u32 flags = c.arg32(3);
    if (!handle_out || !AddressSpace::get().writable(handle_out, 8)) return st::ACCESS_VIOLATION;

    auto dbg = std::make_shared<DebugObject>(flags);
    {
        std::lock_guard lk(g_dbg_obj_mu);
        g_dbg_objects[dbg->id] = dbg;
    }
    u64 h = handles().insert(dbg, access ? access : 0x1FFFFF, handle_attributes(c.arg(2)));
    put_word(handle_out, h);
    return st::SUCCESS;
}

NTSYS(NtSetInformationDebugObject) {
    u64 h = c.arg(0);
    u32 cls = c.arg32(1);
    u64 buf = c.arg(2);
    u32 len = c.arg32(3);
    u64 ret = c.arg(4);

    NTSTATUS s;
    auto dbg = ref_as<DebugObject>(h, ObjType::DebugObject, s);
    if (!dbg) return s;

    // DebugObjectKillProcessOnExitInformation = 1
    if (cls != 1) return st::INVALID_INFO_CLASS;
    if (len < 4) return st::INFO_LENGTH_MISMATCH;
    if (!AddressSpace::get().readable(buf, 4)) return st::ACCESS_VIOLATION;

    dbg->kill_on_close = (*gp<u32>(buf) & 1) != 0;
    {
        ke::Guard g;
        for (ke::Cell* p : ke::processes())
            if (p->debug_host_pid == getpid() && p->debug_object_id == dbg->id) p->debug_kill = dbg->kill_on_close;
    }
    if (ret && AddressSpace::get().writable(ret, 4)) *gp<u32>(ret) = 4;
    return st::SUCCESS;
}

// One that is attached, or is to be.
static std::shared_ptr<Process> debuggee(u64 handle, NTSTATUS& s) {
    if (handle == kCurrentProcess) return s = st::ACCESS_DENIED, nullptr;
    auto p = ref_as<Process>(handle, ObjType::Process, s);
    if (p && (!p->remote || p->stand_in)) return s = st::ACCESS_DENIED, nullptr;  // no process debugs itself
    return p;
}

// The events of a process go to nobody now. What waits for an answer is woken by RpcOp::DebugDetach.
static void forget(DebugObject& dbg, u64 pid) {
    std::lock_guard lk(dbg.mu);
    dbg.attached.erase(pid);
    dbg.late.erase(pid);
    dbg.in_flight.erase(pid);
    std::erase_if(dbg.events, [&](const DebugEvent& ev) { return ev.pid == pid; });
}

NTSYS(NtDebugActiveProcess) {
    NTSTATUS s;
    auto dbg = ref_as<DebugObject>(c.arg(1), ObjType::DebugObject, s);
    if (!dbg) return s;
    auto p = debuggee(c.arg(0), s);
    if (!p) return s;
    if (p->status() != st::PENDING) return st::PROCESS_IS_TERMINATING;
    {
        ke::Guard g;
        if (const int by = debugger_of(*p).host; by && ::kill(by, 0) == 0) return 0xC0000048;  // STATUS_PORT_ALREADY_SET
        // What the process itself reports from now on comes after the events that tell what there is already.
        {
            std::lock_guard lk(dbg->mu);
            dbg->attached.insert(p->pid);
            dbg->late[p->pid];
        }
        set_debugger(*p, {getpid(), dbg->id}, dbg->kill_on_close);
    }
    auto ask = [&](RpcOp op, ke::Message& out) {
        ke::Message in;
        in.op = op;
        in.a[0] = static_cast<u64>(getpid());
        in.a[1] = dbg->id;
        return ke::call(p->host_pid, in, out) && nt_success(out.status);
    };
    ke::Message attached, modules, threads;
    if (!ask(RpcOp::DebugAttach, attached) || !ask(RpcOp::DebugGetModules, modules) || !ask(RpcOp::DebugGetThreads, threads)) {
        let_go(p->pid);
        forget(*dbg, p->pid);
        return st::PROCESS_IS_TERMINATING;
    }

    std::deque<DebugEvent> first;
    const auto bytes = [](const std::u16string& path) { return std::string(reinterpret_cast<const char*>(path.data()), path.size() * 2); };
    first.push_back({DbgState::CreateProcess, p->pid, p->main_tid, p->image_base, p->image.TransferAddress, bytes(p->image_path)});
    std::unordered_set<u64> bases, tids;
    size_t at = 4;
    const auto number = [&](const std::string& d, size_t size) {
        u64 v = 0;
        if (at + size <= d.size()) std::memcpy(&v, d.data() + at, size);
        at += size;
        return v;
    };
    while (at + 28 <= modules.data.size()) {  // {base, size, entry, characters:32, path}
        const u64 base = number(modules.data, 8);
        at += 16;
        const u64 chars = number(modules.data, 4);
        if (at + chars * 2 > modules.data.size()) break;
        bases.insert(base);
        if (base != p->image_base) first.push_back({DbgState::LoadDll, p->pid, p->main_tid, base, 0, modules.data.substr(at, chars * 2)});
        at += chars * 2;
    }
    at = 4;
    while (at + 24 <= threads.data.size()) {  // {id, start, TEB}
        const u64 tid = number(threads.data, 8), start = number(threads.data, 8), teb = number(threads.data, 8);
        tids.insert(tid);
        if (tid != p->main_tid) first.push_back({DbgState::CreateThread, p->pid, tid, teb, start});
    }

    std::vector<DebugEvent> twice;  // what came meanwhile and is among the first ones
    {
        std::lock_guard lk(dbg->mu);
        for (auto& ev : dbg->late[p->pid]) {
            if ((ev.state == DbgState::LoadDll && bases.count(ev.a4)) || (ev.state == DbgState::CreateThread && tids.count(ev.tid))) twice.push_back(ev);
            else first.push_back(std::move(ev));
        }
        dbg->late.erase(p->pid);
        for (auto& ev : first) dbg->events.push_back(std::move(ev));
    }
    for (auto& ev : twice) answer_event(ev, DBG_CONTINUE);
    tell(*dbg);
    return st::SUCCESS;
}

NTSYS(NtRemoveProcessDebug) {
    NTSTATUS s;
    auto dbg = ref_as<DebugObject>(c.arg(1), ObjType::DebugObject, s);
    if (!dbg) return s;
    auto p = debuggee(c.arg(0), s);
    if (!p) return s;
    if (const DebuggerLink link = debugger_of(*p); link.host != getpid() || link.object != dbg->id) return st::PORT_NOT_SET;
    forget(*dbg, p->pid);
    let_go(p->pid);  // wakes all its threads that wait
    tell(*dbg);
    return st::SUCCESS;
}

static void describe(const DebugEvent& ev, DbgUiWaitStateChange& out) {
    out.NewState = ev.state;
    out.AppClientId = {ev.pid, ev.tid};
    const auto file = [&] { return open_debugger_file(std::u16string(reinterpret_cast<const char16_t*>(ev.data.data()), ev.data.size() / 2)); };
    const auto thread = [&](u64 teb) -> u64 {
        auto th = open_thread(ev.pid, ev.tid);
        if (!th) return 0;
        if (th->remote && teb) th->teb = teb;
        return handles().insert(th, 0x1FFFFF);
    };
    auto& info = out.StateInfo;
    switch (ev.state) {
        case DbgState::CreateProcess: {
            auto proc = ke::open_process(ev.pid);
            info.CreateProcessInfo = {};
            info.CreateProcessInfo.HandleToProcess = proc ? handles().insert(proc, 0x1FFFFF) : 0;
            info.CreateProcessInfo.HandleToThread = thread(0);
            info.CreateProcessInfo.NewProcess.FileHandle = file();
            info.CreateProcessInfo.NewProcess.BaseOfImage = ev.a4;
            info.CreateProcessInfo.NewProcess.InitialThread.StartAddress = ev.a5;
            break;
        }
        case DbgState::CreateThread:
            info.CreateThread = {};
            info.CreateThread.HandleToThread = thread(ev.a4);
            info.CreateThread.NewThread.StartAddress = ev.a5;
            break;
        case DbgState::LoadDll:
            info.LoadDll = {};
            info.LoadDll.FileHandle = file();
            info.LoadDll.BaseOfDll = ev.a4;
            break;
        case DbgState::UnloadDll: info.UnloadDll = {ev.a4}; break;
        case DbgState::ExitThread: info.ExitThread = {static_cast<u32>(ev.a4)}; break;
        case DbgState::ExitProcess: info.ExitProcess = {static_cast<u32>(ev.a4)}; break;
        default:
            info.Exception = {};
            if (ev.data.size() >= sizeof(ExceptionRecord)) std::memcpy(&info.Exception.ExceptionRecord, ev.data.data(), sizeof(ExceptionRecord));
            info.Exception.FirstChance = static_cast<u32>(ev.a4);
    }
}

NTSYS(NtWaitForDebugEvent) {
    u64 dbg_handle = c.arg(0);
    [[maybe_unused]] bool alertable = c.flag(1);
    u64 timeout_ptr = c.arg(2);
    u64 change_ptr = c.arg(3);

    if (!change_ptr || !AddressSpace::get().writable(change_ptr, sizeof(DbgUiWaitStateChange))) {
        return st::ACCESS_VIOLATION;
    }

    NTSTATUS s;
    auto dbg = ref_as<DebugObject>(dbg_handle, ObjType::DebugObject, s);
    if (!dbg) return s;

    bool has_timeout = timeout_ptr != 0;
    int64_t timeout_ms = -1;  // -1 = infinite
    if (has_timeout) {
        if (!AddressSpace::get().readable(timeout_ptr, 8)) return st::ACCESS_VIOLATION;
        int64_t t = *gp<int64_t>(timeout_ptr);
        if (t == 0) {
            timeout_ms = 0;
        } else if (t < 0) {
            // Negative value indicates relative time in 100ns units
            timeout_ms = (-t) / 10000;
            if (timeout_ms == 0 && t != 0) timeout_ms = 1;
        } else {
            // Absolute system time (100ns since 1601)
            int64_t now = static_cast<int64_t>(system_time_100ns());
            if (t <= now) timeout_ms = 0;
            else timeout_ms = (t - now) / 10000;
        }
    }

    auto deadline = timeout_ms > 0 ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms)
                                   : std::chrono::steady_clock::time_point{};
    DebugEvent ev;
    {
        std::unique_lock lk(dbg->mu);
        auto it = dbg->next();
        for (; it == dbg->events.end(); it = dbg->next()) {
            if (c.th && ends_in_call(*c.th)) return st::THREAD_IS_TERMINATING;
            if (timeout_ms == 0) return st::TIMEOUT;
            if (timeout_ms > 0) {
                auto now = std::chrono::steady_clock::now();
                if (now >= deadline) return st::TIMEOUT;
                auto step = std::min(deadline, now + std::chrono::milliseconds(50));
                dbg->cv.wait_until(lk, step);
            } else {
                dbg->cv.wait_for(lk, std::chrono::milliseconds(50));
            }
        }
        ev = *it;
        dbg->events.erase(it);
        dbg->in_flight[ev.pid] = ev;
    }

    DbgUiWaitStateChange change;
    describe(ev, change);
    std::memcpy(gp<void>(change_ptr), &change, sizeof change);
    return st::SUCCESS;
}

NTSYS(NtDebugContinue) {
    u64 dbg_handle = c.arg(0);
    u64 cid_ptr = c.arg(1);
    NTSTATUS continue_status = static_cast<NTSTATUS>(c.arg32(2));

    if (!cid_ptr || !AddressSpace::get().readable(cid_ptr, 16)) return st::ACCESS_VIOLATION;
    u64 pid = *gp<u64>(cid_ptr);
    u64 tid = *gp<u64>(cid_ptr + 8);

    NTSTATUS s;
    auto dbg = ref_as<DebugObject>(dbg_handle, ObjType::DebugObject, s);
    if (!dbg) return s;

    DebugEvent ev;
    {
        std::lock_guard lk(dbg->mu);
        auto it = dbg->in_flight.find(pid);
        if (it == dbg->in_flight.end() || it->second.tid != tid) return st::INVALID_PARAMETER;
        ev = std::move(it->second);
        dbg->in_flight.erase(it);
    }
    answer_event(ev, continue_status);
    tell(*dbg);  // the next event of this process can go now
    return st::SUCCESS;
}

NTSYS(NtSetDebugFilterState) { return st::SUCCESS; }

}  // namespace pn
