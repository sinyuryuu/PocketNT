#include "object.hpp"

#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <utility>

#include "ke.hpp"
#include "thread.hpp"

namespace pn {

u64 allocate_luid() {
    static std::atomic<u64> next{0x10000};
    return (static_cast<u64>(getpid()) << 24) + next++;
}

const char* type_name(ObjType t) {
    static const char* names[] = {"File", "Directory", "SymbolicLink", "Event", "Mutant", "Semaphore", "Timer",
                                  "Section", "Key", "Process", "Thread", "Token", "IoCompletion", "KeyedEvent",
                                  "TpWorkerFactory", "Job", "ALPC Port", "WaitCompletionPacket", "DxgkSharedResource", "Driver", "DebugObject", "Other", "Composition"};
    static_assert(sizeof(names) / sizeof(names[0]) == kObjTypes, "object type names and handle counters must cover the same types");
    return names[static_cast<int>(t)];
}

std::mutex& wait_mutex() {
    static std::mutex m;
    return m;
}

std::condition_variable& wait_cv() {
    static std::condition_variable cv;
    return cv;
}

static std::vector<ObjectWakeup*> g_wakeups;  // guarded by wait_mutex()

static void count_waits(const std::vector<std::shared_ptr<Object>>* objects, u32 by) {
    if (objects)
        for (auto& o : *objects) o->waits += by;
}

ObjectWakeup::ObjectWakeup(std::atomic<u32>* s, const std::vector<std::shared_ptr<Object>>* objs, Thread* a)
    : seq(s), objects(objs), alert(a) {
    std::lock_guard lk(wait_mutex());
    g_wakeups.push_back(this);
    count_waits(objects, 1);
}

ObjectWakeup::~ObjectWakeup() {
    std::lock_guard lk(wait_mutex());
    std::erase(g_wakeups, this);
    count_waits(objects, ~0u);
}

std::condition_variable& async_cv() {
    static std::condition_variable cv;
    return cv;
}

static Waiter *g_waiters = nullptr, *g_oldest = nullptr;  // guarded by wait_mutex(); the newest first

void Waiter::leave() {
    if (NTSTATUS none; shared) ke::leave(shared, none);
    if (!listed) return;
    listed = false;
    (prev ? prev->next : g_waiters) = next;
    (next ? next->prev : g_oldest) = prev;
    count_waits(objects, ~0u);
}

bool Waiter::take() {
    if (taken) return true;
    if (packet && packet_of.expired()) return false;
    ke::Guard g(shared != nullptr);
    if (shared && ke::ended(shared)) return give_up();
    if (!take_signaled(*objects, all, thread, result)) return false;
    if (NTSTATUS none; shared) ke::leave(shared, none);
    return taken = true;
}

bool Waiter::give_up() {
    if (taken || !shared) return taken;
    if (!ke::leave(shared, result)) return false;
    return taken = true;
}

void enlist_waiters(Object& o) {
    for (Waiter* w = o.waits ? g_oldest : nullptr; w; w = w->prev)
        if (w->takes && !w->taken && std::any_of(w->objects->begin(), w->objects->end(), [&](auto& x) { return x.get() == &o; }))
            ke::enlist(w->shared, *w->objects, w->all, w->thread ? w->thread->tid : 0);
}

void Waiter::join() {
    listed = true;
    prev = nullptr;
    next = g_waiters;
    (next ? next->prev : g_oldest) = this;
    g_waiters = this;
    count_waits(objects, 1);
    if (!takes || std::none_of(objects->begin(), objects->end(), [](auto& o) { return o->cell != nullptr; })) return;
    ke::Guard g;  // nobody signals one of them between this look and its place among those who wait
    if (!take()) ke::enlist(shared, *objects, all, thread ? thread->tid : 0);
}

void Waiter::wait(std::unique_lock<std::mutex>& lk, const std::chrono::steady_clock::time_point* deadline) {
    if (!listed) {
        join();
        if (taken) return;
    }
    woken = false;
    if (deadline) cv.wait_until(lk, *deadline);
    else cv.wait(lk);
    woken = true;  // it is about to look, whatever ended the wait
}

static void bump(std::atomic<u32>& seq) {
    seq.fetch_add(1);
    syscall(SYS_futex, reinterpret_cast<u32*>(&seq), FUTEX_WAKE, 0x7FFFFFFF, nullptr, nullptr, 0);
}

static void wake(Waiter& w) {
    if (w.packet) return async_cv().notify_all();
    if (w.port) {
        if (w.woken) return;  // another packet is for another thread
        w.woken = w.seq != nullptr;
    }
    if (w.seq) return bump(*w.seq);
    if (w.woken) return;
    w.woken = true;
    w.cv.notify_one();
}

static void bump_one(ObjectWakeup& w) { bump(*w.seq); }

static void bump_wakeups() {
    for (ObjectWakeup* w : g_wakeups) bump_one(*w);
}

void wake_waiters() {
    for (Waiter* w = g_waiters; w; w = w->next) wake(*w);
    wait_cv().notify_all();
    async_cv().notify_all();
    bump_wakeups();
    ke::mail_self();
}

void wake_for_ports() {
    auto for_port = [](auto* objects) {
        return objects && std::any_of(objects->begin(), objects->end(), [](auto& x) { return x->type == ObjType::Port; });
    };
    for (Waiter* w = g_waiters; w; w = w->next)
        if (!w->woken && for_port(w->objects)) wake(*w);
    for (ObjectWakeup* w : g_wakeups)
        if (for_port(w->objects)) bump_one(*w);
    if (async_shared(true)) async_cv().notify_all();
}

void wake_shared() {
    for (Waiter* w = g_waiters; w; w = w->next) {
        if (w->woken || (!w->objects && (w->port || w->alert))) continue;  // packets and alerts come from here
        bool shared = !w->objects;
        if (w->objects)
            for (auto& x : *w->objects) shared |= x->shared();
        if (shared) wake(*w);
    }
    wait_cv().notify_all();
    if (async_shared()) async_cv().notify_all();
    for (ObjectWakeup* w : g_wakeups) {
        bool shared = !w->objects && !w->alert;
        if (w->objects)
            for (auto& x : *w->objects) shared |= x->shared();
        if (shared) bump_one(*w);
    }
}

bool take_signaled(const std::vector<std::shared_ptr<Object>>& objects, bool all, Thread* thread, NTSTATUS& result) {
    bool shared = false;
    for (auto& o : objects) shared |= o->cell != nullptr;
    ke::Guard g(shared);  // looking and taking are one step for every process
    auto ready = [&](Object* o) { return !o->waitable() || o->signaled(thread); };
    if (all) {
        for (auto& o : objects)
            if (!ready(o.get())) return false;
        bool abandoned = false;
        for (auto& o : objects) {
            abandoned |= o->abandoned_before();
            o->consume(thread);
        }
        result = abandoned ? st::ABANDONED : st::SUCCESS;
        return true;
    }
    for (size_t i = 0; i < objects.size(); ++i) {
        if (!ready(objects[i].get())) continue;
        const bool abandoned = objects[i]->abandoned_before();
        objects[i]->consume(thread);
        result = static_cast<NTSTATUS>(i) | (abandoned ? st::ABANDONED : 0);
        return true;
    }
    return false;
}

void wake_object(Object& o) {
    // Most signals are for nobody. Another object may stand for the same one of another process: then it is not known.
    u32 left = o.cell ? ~0u : o.waits;
    auto among = [&](auto& objects) {
        return std::any_of(objects.begin(), objects.end(), [&](auto& x) { return x.get() == &o || (o.cell && x->cell == o.cell); });
    };
    for (ObjectWakeup* w : g_wakeups) {
        if (!w->objects) {
            if (!w->alert) bump_one(*w);
        } else if (left && among(*w->objects)) {
            --left;
            bump_one(*w);
        }
    }
    // The only one is mostly a thread with much to do, which has not waited for long.
    const bool one = left == 1;
    for (Waiter* w = one ? g_waiters : g_oldest; w && left; w = one ? w->next : w->prev) {
        if (!w->objects || w->taken || !among(*w->objects)) continue;
        --left;
        if (!w->takes || w->take()) wake(*w);
    }
    if (o.watched || o.cell) async_cv().notify_all();
}

void wake_port(Object& port) {
    for (Waiter* w = g_waiters; w; w = w->next)
        if (w->port == &port && !w->woken) {
            wake(*w);
            break;
        }
    wake_object(port);
}

void wake_alerted(Thread& t) {
    for (Waiter* w = g_waiters; w; w = w->next)
        if (w->alert == &t) wake(*w);
    for (ObjectWakeup* w : g_wakeups)
        if (w->alert == &t) bump_one(*w);
}

void wake_thread(Thread& t) {
    for (Waiter* w = g_waiters; w; w = w->next)
        if (w->thread == &t || w->alert == &t) wake(*w);
    for (ObjectWakeup* w : g_wakeups)
        if (w->alert == &t) bump_one(*w);
    if (t.waits_for_mail) ke::mail_self();
}

Object::~Object() {
    if (cell) ke::release(cell);
}

void signal_changed(Object& o) {
    if (o.cell) {
        ke::Guard g;
        ke::hand_over(o.cell);
        ke::changed(o.cell);
    }
    wake_object(o);
}

u32 Process::status() const {
    // Our own children report through their control socket, with what else the parent has to know.
    if (exit_status != st::PENDING || !cell || ctl >= 0) return exit_status;
    return cell->exit_status;
}

u32 Thread::status() const {
    if (cell) {
        ke::Guard g;
        if (cell->state) return cell->exit_status;
    }
    if (remote && remote->signaled(nullptr)) return remote->status();
    return exited ? exit_status : st::PENDING;
}

bool Thread::signaled(Thread*) const {
    if (exited || (remote && remote->signaled(nullptr))) return true;
    if (!cell) return false;
    ke::Guard g;
    return cell->state;
}

bool Event::get() const { return cell ? cell->state : local; }

void Event::set(bool on) {
    if (cell) {
        ke::Guard g;
        cell->state = on;
        if (on) ke::hand_over(cell), ke::changed(cell);
    } else {
        local = on;
    }
    if (on) wake_object(*this);
}

void Event::consume(Thread*) {
    if (manual) return;
    if (cell) cell->state = false;
    else local = false;
}

int32_t& Semaphore::value() const { return cell ? cell->count : const_cast<int32_t&>(count); }

bool Semaphore::add(int32_t n, int32_t* before) {
    ke::Guard g(cell != nullptr);
    int32_t& v = value();
    if (n <= 0 || v > max - n) return false;
    if (before) *before = v;
    v += n;
    signal_changed(*this);
    return true;
}

// The mutants of this process alone that a thread has: when it ends, they are free.
static std::mutex g_owned_mutex;
static std::vector<Mutant*> g_owned;

u64 Mutant::owner_now() const { return cell ? cell->owner : owner; }
u32 Mutant::depth() const { return cell ? cell->recursion : recursion; }

bool Mutant::signaled(Thread* t) const {
    u64 o = owner_now();
    return !o || (t && o == t->tid);
}

void Mutant::consume(Thread* t) {
    u64 tid = t ? t->tid : 0;
    if (cell) {
        cell->owner = tid;
        cell->recursion++;
    } else {
        owner = tid;
        if (!recursion++ && tid) {
            std::lock_guard lk(g_owned_mutex);
            g_owned.push_back(this);
        }
    }
}

static void disown(Mutant* m) {
    std::lock_guard lk(g_owned_mutex);
    std::erase(g_owned, m);
}

Mutant::~Mutant() { disown(this); }

bool Mutant::abandoned_before() { return std::exchange(cell ? cell->abandoned : abandoned, false); }

void abandon_mutants(u64 tid) {
    ke::thread_ended(tid);
    std::vector<std::shared_ptr<Object>> had;  // the last reference may be this one: it goes without the lock
    {
        std::lock_guard lk(g_owned_mutex);
        for (Mutant* m : g_owned)
            if (auto o = m->weak_from_this().lock(); o && m->owner == tid) had.push_back(std::move(o));
    }
    if (had.empty()) return;
    std::lock_guard lk(wait_mutex());
    for (auto& o : had) {
        auto* m = static_cast<Mutant*>(o.get());
        disown(m);
        if (m->cell || m->owner != tid) continue;  // other processes have it, too: that is done already
        m->owner = 0;
        m->recursion = 0;
        m->abandoned = true;
        wake_object(*m);
    }
}

bool Mutant::drop(u64 tid, i32* before) {
    ke::Guard g(cell != nullptr);
    if (owner_now() != tid) return false;
    if (before) *before = 1 - static_cast<i32>(depth());
    u32& r = cell ? cell->recursion : recursion;
    if (--r == 0) {
        (cell ? cell->owner : owner) = 0;
        disown(this);
        signal_changed(*this);
    }
    return true;
}

HandleTable& handles() {
    static HandleTable t;
    return t;
}

u64 HandleTable::insert(std::shared_ptr<Object> obj, u32 access, u32 attributes) {
    std::lock_guard lk(mu_);
    u32 idx;
    if (!free_.empty()) {
        idx = free_.back();
        free_.pop_back();
    } else {
        idx = static_cast<u32>(entries_.size());
        entries_.emplace_back();
    }
    if (counts_) ++counts_[static_cast<size_t>(obj->type)];
    entries_[idx] = HandleEntry{std::move(obj), access, attributes};
    return (static_cast<u64>(idx) + 1) * 4;
}

bool HandleTable::insert_at(u64 handle, std::shared_ptr<Object> obj, u32 access, u32 attributes) {
    handle &= ~3ull;  // the low bits are the program's own
    if (!handle || handle > 0xFFFFFFFFull) return false;
    std::lock_guard lk(mu_);
    u64 idx = handle / 4 - 1;
    while (entries_.size() <= idx) {
        free_.push_back(static_cast<u32>(entries_.size()));
        entries_.emplace_back();
    }
    if (entries_[idx].obj) return false;
    free_.erase(std::remove(free_.begin(), free_.end(), static_cast<u32>(idx)), free_.end());
    if (counts_) ++counts_[static_cast<size_t>(obj->type)];
    entries_[idx] = HandleEntry{std::move(obj), access, attributes};
    return true;
}

bool HandleTable::set_attributes(u64 handle, u32 attributes) {
    handle &= ~3ull;  // the low bits are the program's own
    if (!handle || handle > 0xFFFFFFFFull) return false;
    std::lock_guard lk(mu_);
    u64 idx = handle / 4 - 1;
    if (idx >= entries_.size() || !entries_[idx].obj) return false;
    entries_[idx].attributes = attributes;
    return true;
}

size_t HandleTable::count() {
    std::lock_guard lk(mu_);
    return entries_.size() - free_.size();
}

std::vector<std::pair<u64, HandleEntry>> HandleTable::snapshot() {
    std::lock_guard lk(mu_);
    std::vector<std::pair<u64, HandleEntry>> out;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].obj) out.emplace_back((i + 1) * 4, entries_[i]);
    return out;
}

std::shared_ptr<Object> HandleTable::get(u64 handle) {
    HandleEntry e;
    return entry(handle, e) ? e.obj : nullptr;
}

bool HandleTable::entry(u64 handle, HandleEntry& out) {
    handle &= ~3ull;  // the low bits are the program's own
    if (!handle || handle > 0xFFFFFFFFull) return false;
    std::lock_guard lk(mu_);
    u64 idx = handle / 4 - 1;
    if (idx >= entries_.size() || !entries_[idx].obj) return false;
    out = entries_[idx];
    return true;
}

bool HandleTable::holds(const Object* obj) {
    std::lock_guard lk(mu_);
    return std::any_of(entries_.begin(), entries_.end(), [&](auto& e) { return e.obj.get() == obj; });
}

std::pair<u32, u32> HandleTable::count_of(ObjType type) {
    std::lock_guard lk(mu_);
    std::vector<const Object*> all;
    for (auto& e : entries_)
        if (e.obj && e.obj->type == type) all.push_back(e.obj.get());
    const u32 n = static_cast<u32>(all.size());
    std::sort(all.begin(), all.end());
    return {n, static_cast<u32>(std::unique(all.begin(), all.end()) - all.begin())};
}

void HandleTable::count_in(std::atomic<u32>* counts) {
    std::lock_guard lk(mu_);
    counts_ = counts;
    if (!counts) return;
    for (size_t i = 0; i < kObjTypes; ++i) counts[i] = 0;
    for (auto& e : entries_)
        if (e.obj) ++counts[static_cast<size_t>(e.obj->type)];
}

NTSTATUS HandleTable::close(u64 handle) {
    std::shared_ptr<Object> dropped;  // released outside the lock
    {
        std::lock_guard lk(mu_);
        handle &= ~3ull;  // the low bits are the program's own
        if (!handle || handle > 0xFFFFFFFFull) return st::INVALID_HANDLE;
        u64 idx = handle / 4 - 1;
        if (idx >= entries_.size() || !entries_[idx].obj) return st::INVALID_HANDLE;
        dropped = std::move(entries_[idx].obj);
        if (counts_) --counts_[static_cast<size_t>(dropped->type)];
        entries_[idx] = {};
        free_.push_back(static_cast<u32>(idx));
    }
    return st::SUCCESS;
}

Namespace& Namespace::get() {
    static Namespace ns;
    return ns;
}

std::shared_ptr<Object> Namespace::lookup(const std::u16string& path) {
    std::lock_guard lk(mu_);
    auto key = upcase(path);
    if (auto p = permanent_.find(key); p != permanent_.end()) return p->second;
    auto it = names_.find(key);
    if (it == names_.end()) return nullptr;
    auto o = it->second.lock();
    if (!o) names_.erase(it);
    return o;
}

bool Namespace::insert(const std::u16string& path, std::shared_ptr<Object> obj, std::shared_ptr<Object>& existing) {
    std::lock_guard lk(mu_);
    auto key = upcase(path);
    if (auto p = permanent_.find(key); p != permanent_.end()) {
        existing = p->second;
        return false;
    }
    auto it = names_.find(key);
    if (it != names_.end()) {
        if (auto o = it->second.lock()) {
            existing = o;
            return false;
        }
    }
    obj->name = path;
    if (obj->type == ObjType::Directory || obj->type == ObjType::SymbolicLink || obj->type == ObjType::Driver)
        permanent_[key] = obj;
    else
        names_[key] = obj;
    return true;
}

void Namespace::remove(const std::u16string& path, Object* obj) {
    std::lock_guard lk(mu_);
    auto key = upcase(path);
    auto it = names_.find(key);
    if (it != names_.end() && it->second.lock().get() == obj) names_.erase(it);
}

std::vector<std::pair<std::u16string, std::shared_ptr<Object>>> Namespace::list(const std::u16string& dir) {
    std::lock_guard lk(mu_);
    std::vector<std::pair<std::u16string, std::shared_ptr<Object>>> out;
    auto prefix = upcase(dir);
    if (prefix.empty() || prefix.back() != u'\\') prefix += u'\\';
    auto take = [&](const std::u16string& key, std::shared_ptr<Object> o) {
        if (!o || key.size() <= prefix.size() || key.compare(0, prefix.size(), prefix) != 0) return;
        if (key.find(u'\\', prefix.size()) != std::u16string::npos) return;
        out.emplace_back(o->name.substr(prefix.size()), o);
    };
    for (auto& [k, o] : permanent_) take(k, o);
    for (auto& [k, w] : names_) take(k, w.lock());
    return out;
}

}  // namespace pn
