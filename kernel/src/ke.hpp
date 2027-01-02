// Kernel objects that more than one process uses.
//
// An object is private to its process until it gets a name or is handed to another process.
// Then its state moves to a cell in the session's shared memory, and the object in each
// process that has a handle to it is a proxy of that cell. One lock guards all cells. A
// change of state wakes the processes that hold the cell: each has a bridge thread that
// passes the wake-up on to its own waiting threads.
//
// Each process also answers calls from the others (handles to duplicate, memory to
// allocate) on an abstract socket of its own; descriptors travel with them.
#pragma once
#include <atomic>
#include <string>
#include <vector>

#include "hostinfo.hpp"
#include "image.hpp"
#include "object.hpp"
#include "spawn.hpp"
#include "win32k/session.hpp"

namespace pn {
struct Process;
}

namespace pn::ke {

using win32k::sstring;

constexpr int kMaxProcesses = 256;

// Some of the processes, by their slots.
struct Slots {
    u64 w[kMaxProcesses / 64] = {};
    static Slots one(int i) {
        Slots s;
        if (i >= 0) s.w[i / 64] = 1ull << (i % 64);
        return s;
    }
    bool has(int i) const { return i >= 0 && (w[i / 64] >> (i % 64) & 1); }
    void add(const Slots& o) { for (int i = 0; i < kMaxProcesses / 64; ++i) w[i] |= o.w[i]; }
    void remove(const Slots& o) { for (int i = 0; i < kMaxProcesses / 64; ++i) w[i] &= ~o.w[i]; }
    explicit operator bool() const { for (u64 x : w) if (x) return true; return false; }
    template <typename F> void each(F f) const {
        for (int i = 0; i < kMaxProcesses / 64; ++i)
            for (u64 x = w[i]; x; x &= x - 1) f(i * 64 + __builtin_ctzll(x));
    }
};

struct Port;  // nt/alpc.cpp
struct Cell;

// A thread that waits, as the other processes see it: who signals a cell gives it to this wait at once.
struct Wait {
    struct Link {
        Cell* cell = nullptr;  // what it waits for; null if that is not a cell, or not one of an event, a semaphore or a mutant
        Wait* wait = nullptr;
        Link *prev = nullptr, *next = nullptr;
    };
    u64 tid = 0;
    i32 slot = -1;      // its process's
    bool all = false;   // it ends only when all of them are signaled
    bool taken = false; // it has ended, and has what it waited for: the one whose number is in `result`, or all
    NTSTATUS result = 0;
    u32 count = 0;
    Link* links = nullptr;  // one for each object, in order
};

// A job object (nt/job.cpp). Its processes and who tells its port may outlive the object.
struct Job {
    static constexpr u32 kRing = 128;
    u32 refs = 1;
    Cell* cell = nullptr;   // the object, while there is a handle to it
    Job* parent = nullptr;  // the job its processes were in before
    alignas(8) u8 limits[144] = {};  // JOBOBJECT_EXTENDED_LIMIT_INFORMATION
    u32 ui = 0, total = 0, active = 0, terminated = 0;
    HostUsage used;  // by its processes that have ended
    bool port = false;
    std::atomic<u32> posted{0};  // messages ever; the last ones are in the ring
    struct {
        u32 message;
        u64 pid;
    } ring[kRing] = {};
    u32 flags() const { return *reinterpret_cast<const u32*>(limits + 16); }
    u32 active_limit() const { return *reinterpret_cast<const u32*>(limits + 40); }
};

constexpr u32 kCellMagic = 0x4C4C4543;

struct Cell {
    u32 magic = kCellMagic;
    ObjType type{};
    bool manual = false, state = false, abandoned = false;
    std::atomic<u32> in_flight{0};  // references on their way to a process
    Slots holders;                  // processes with a proxy
    i32 count = 0, max = 0;
    u64 owner = 0;  // the thread that has the mutant
    u32 recursion = 0;
    Cell *prev = nullptr, *next = nullptr;
    Wait::Link *first_wait = nullptr, *last_wait = nullptr;  // who waits for it, the longest first
    sstring name;
    Label label;
    // sections
    u64 size = 0, mem = 0, block = 0;  // mem: where in the session's memory, for one with no file
    u32 prot = 0, attrs = 0;
    bool image = false;
    sstring nt_path;
    std::basic_string<char, std::char_traits<char>, win32k::ShmAlloc<char>> host_path;
    // processes
    u32 exit_status = st::PENDING;
    u64 pid = 0, parent = 0, peb = 0, params = 0, main_tid = 0, main_teb = 0, image_base = 0;
    i32 host_pid = 0;
    u64 token = 0;  // token_state() of what it runs with
    u8 protection = 0;
    u64 image_dev = 0, image_ino = 0;
    u64 ended = 0;  // when, and what it and its first thread had used by then
    HostUsage used;
    HostThread main_used;
    SectionImageInformation info{};
    sstring command_line;
    std::basic_string<char, std::char_traits<char>, win32k::ShmAlloc<char>> last_exception;  // crash.hpp
    Cell* wnf_event = nullptr;  // set when a state it subscribed to changed (nt/wnf.cpp)
    // ports
    Port* port = nullptr;
    // jobs, and processes that are in one
    Job* job = nullptr;
    // processes: who debugs it (nt/debug.cpp)
    i32 debug_host_pid = 0;
    u64 debug_object_id = 0;
    bool no_debug_inherit = false;
    bool debug_kill = false;  // it ends with its debugger
};

// The lock. Take wait_mutex() first if both are needed. Recursive.
void lock();
void unlock();
struct Guard {
    explicit Guard(bool on = true) : on(on) { if (on) lock(); }
    ~Guard() { if (on) unlock(); }
    Guard(const Guard&) = delete;
    bool on;
};

// This process joins: it gets a slot, a cell of its own (process()'s), and, with start(), the
// threads that listen for the others.
void attach(u64 parent_pid);
void start();
// It ends: what it held goes. The host does the same for processes that died.
void detach(u32 status);
// It is about to end: what it has used is noted while Linux still knows it. Call with the lock held.
void keep_usage(Cell* process);
void add_usage(HostUsage& to, const HostUsage& u);
void reap_dead();
bool someone_ends();  // a process was ended from outside and is not taken out of the session yet
std::vector<std::pair<int, std::u16string>> running();  // every process, and its program
// When the phone started. Worked out once: programs know a process by its id and the time it began, which must not differ
// from one question to the next.
u64 boot_time();
void kill_all();  // ends every process of the session at once
std::vector<u32> user_programs();  // the ids of the processes that run as the user

// Moves an object's state into a cell. False if its type cannot be shared this way.
// Call with wait_mutex() held.
bool share(const std::shared_ptr<Object>& o);
// A manual-reset event of the kernel's own, which stays for as long as the session does.
void permanent_event(const std::u16string& path);
// A section with a name: a copy of one just made that all processes can map.
std::shared_ptr<Object> share_section(const Section& s);
// This process's object for a cell.
std::shared_ptr<Object> proxy(Cell* c);
Cell* new_port_cell();  // Guard held; the proxy comes next
// This process's port objects. Guard held.
std::vector<std::shared_ptr<Object>> local_ports();
// A last reference in this process went (~Object).
void release(Cell* c);
// After a change of state: wakes the other processes that hold the cell. Guard held.
void changed(Cell* c);
// The same after a message of a port: only who waits for a port has to look.
void arrived(Cell* c);
// A thread that waits for packets of ports may watch the door itself: a message then wakes it, and no thread that only passes it on.
// One of a process at a time; wait_mutex() held, but for the wait. Who has left looks once more for what came meanwhile (alpc_announce).
bool keep_door();
void leave_door();
std::atomic<u32>& door();
void wait_door(std::atomic<u32>& door, u32 seen, const std::chrono::steady_clock::time_point* deadline);
// Gives what is signaled to who waits for it, the longest first, in whatever process. Guard held, and changed() comes next: that
// wakes them.
void hand_over(Cell* c);
// A wait begins, or one of its objects has become a cell. Guard held.
void enlist(Wait*& w, const std::vector<std::shared_ptr<Object>>& objects, bool all, u64 tid);
bool ended(const Wait* w);  // whether it has got what it waited for. Guard held.
// It ends, or is given up. True if it has got what it waited for. Takes the lock.
bool leave(Wait*& w, NTSTATUS& result);
void wake_holders(Slots slots, bool for_ports = false);
// Waits for messages of ports. Who sends one wakes the reader in the other process itself: no thread
// there has to pass it on. Look for the message after mail_seen() and before wait_mail().
void mail(Cell* c);  // to all that hold the port. Guard held.
void mail_self();
u32 mail_seen();
void wait_mail(u32 seen, const std::chrono::steady_clock::time_point* deadline);  // no lock held
// Mutants a thread that ended still had.
void thread_ended(u64 tid);
void thread_exited(Thread& th);  // wait_mutex held: publish completion to remote handles

// Named objects, for all processes. Guard held.
Cell* find_name(const std::u16string& path);
void set_name(Cell* c, const std::u16string& path);
void add_directory(const std::u16string& path);
void remove_directory(const std::u16string& path);
bool has_directory(const std::u16string& path);
std::vector<std::pair<std::u16string, ObjType>> names_in(const std::u16string& directory);

// Jobs. All with the Guard held.
constexpr u32 JOB_MSG_ACTIVE_PROCESS_ZERO = 4, JOB_MSG_NEW_PROCESS = 6, JOB_MSG_EXIT_PROCESS = 7;
bool in_job(const Cell* process, const Job* job);
void join(Cell* process, Job* job);
void post(Job* job, u32 message, u64 pid);
void end_members(Job* job, u32 status, i32 but);  // all but the process with this host id
void unref(Job* job);

// Processes. By their Windows process id; null if there is none (any more).
std::shared_ptr<Process> open_process(u64 pid, bool ended = false);  // ended: also one that is only held
// System processes whose work the kernel does. They only have a name and an id.
constexpr u32 csrss_pid(u32 session) { return session ? 0x38 : 0x28; }
struct StandIn {
    u64 pid, parent;
    u32 session;
    const char16_t* name;
};
inline constexpr StandIn stand_ins[] = {{4, 0, 0, u"System"},      {0x20, 4, 0, u"smss.exe"},   {csrss_pid(0), 0x20, 0, u"csrss.exe"},
                                        {0x30, 0x20, 0, u"wininit.exe"}, {csrss_pid(1), 0x20, 1, u"csrss.exe"}, {0x40, 0x20, 1, u"winlogon.exe"}};
// Makes a child's object the proxy of its process.
void adopt_process(u64 pid, const std::shared_ptr<Process>& p);
std::vector<Cell*> processes();  // Guard held
bool room_for_process();  // whether one more can start
u32 handles_elsewhere(ObjType type);  // that the other processes have to objects of a type
u64 process_of_thread(u64 tid);

// ---- objects on the way between processes ----

// Describes an object for another process; descriptors are appended to fds (the caller closes
// them). False if it cannot go.
// A cell on its way to another process, as a number; 0: there is none. Whoever gets it calls receive_cell, once.
u64 send_cell(const Object& o);
std::shared_ptr<Object> receive_cell(u64 cell);
bool encode_object(const std::shared_ptr<Object>& o, SpecHandle& h, std::vector<int>& fds);
// Makes it there. fds are what arrived; the ones used are taken over.
std::shared_ptr<Object> decode_object(const SpecHandle& h, std::vector<int>& fds);

struct Message {
    RpcOp op{};
    u32 status = 0;
    u64 a[6] = {};
    std::vector<SpecHandle> objects;
    std::vector<int> fds;
    std::string data;
};
// One call to another process's kernel. False if it is gone.
bool call(i32 host_pid, Message& in, Message& out);

}  // namespace pn::ke
