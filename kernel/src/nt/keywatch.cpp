// NtNotifyChangeKey. Every change of the registry is in its journal, whichever process made it: there we look for those that
// somebody waits for. One thread of the process does that, and only while a request waits; what changes between two requests of
// a handle is found when the next one comes, as on Windows.
//
// Lock order: watch_mutex(), then wait_mutex().
#include "keywatch.hpp"

#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <deque>

#include "../ke.hpp"
#include "../log.hpp"
#include "../registry.hpp"
#include "../thread.hpp"

namespace pn {

namespace {

constexpr NTSTATUS S_PENDING = 0x103, S_CLEANUP = 0x10B, S_ENUM_DIR = 0x10C;

struct Request {
    std::weak_ptr<Thread> thread;
    std::shared_ptr<Event> event;
    u64 apc = 0, context = 0;
    LateStatus iosb;
    bool done = false;
};

std::mutex& watch_mutex() {
    static std::mutex m;
    return m;
}

std::vector<std::weak_ptr<KeyWatch>>& watches() {
    static auto& all = *new std::vector<std::weak_ptr<KeyWatch>>;
    return all;
}

u64 g_looked = 0;     // how far we have looked through the journal
bool g_waits = false;  // a request waits
std::condition_variable g_wanted;

void finish(Request& r, NTSTATUS s) {  // wait_mutex not held
    std::lock_guard lk(wait_mutex());
    r.iosb.put(s, 0);
    if (r.event) r.event->set(true);
    if (r.apc)
        if (auto th = r.thread.lock()) th->apcs.push_back(Apc{r.apc, r.context, r.iosb.at, 0});
    r.done = true;
    wake_waiters();
}

}  // namespace

struct KeyWatch {
    std::vector<RegWatch> keys;
    std::deque<std::shared_ptr<Request>> requests;
    bool changed() const { return std::any_of(keys.begin(), keys.end(), [](const RegWatch& k) { return k.changed; }); }
};

namespace {

// Looks through what is new in the journal, and ends the requests it is for. watch_mutex() held.
void look() {
    std::vector<std::shared_ptr<KeyWatch>> all;
    std::vector<RegWatch*> keys;
    std::erase_if(watches(), [&](auto& weak) {
        auto w = weak.lock();
        if (!w) return true;
        for (RegWatch& k : w->keys) keys.push_back(&k);
        all.push_back(std::move(w));
        return false;
    });
    g_looked = reg_find_changes(g_looked, keys);
    g_waits = false;
    for (auto& w : all) {
        if (w->requests.empty()) continue;
        if (!w->changed()) {
            g_waits = true;
            continue;
        }
        for (RegWatch& k : w->keys) k.changed = false;
        for (auto& r : w->requests) finish(*r, S_ENUM_DIR);
        w->requests.clear();
    }
}

void* watch_main(void*) {
    for (;;) {
        u64 looked;
        {
            std::unique_lock lk(watch_mutex());
            g_wanted.wait(lk, [] { return g_waits; });
            look();
            if (!g_waits) continue;
            looked = g_looked;
        }
        reg_wait_change(looked);
        usleep(2000);  // an installer writes thousands of values: not one wakeup for each
    }
}

void start_thread() {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &attr, watch_main, nullptr) != 0) fatal("cannot start the thread that watches the registry");
    pthread_attr_destroy(&attr);
}

}  // namespace

NTSTATUS watch_keys(Call& c, std::shared_ptr<KeyWatch>& at, std::vector<std::u16string> paths, const KeyRequest& q) {
    NTSTATUS s;
    auto r = std::make_shared<Request>();
    if (q.event && !(r->event = ref_as<Event>(q.event, ObjType::Event, s))) return s;
    if (c.th) r->thread = std::static_pointer_cast<Thread>(c.th->shared_from_this());
    r->apc = q.apc >= 0x10000 ? q.apc : 0;  // the first 64 KB are no addresses
    r->context = q.context;
    r->iosb.at = q.iosb;
    if (q.async) r->iosb.pend();
    {
        std::lock_guard lk(watch_mutex());
        static bool started = false;
        if (!started) start_thread(), started = true;
        if (watches().empty()) g_looked = reg_journal_end();
        else look();
        if (!at) {
            // What a handle listens for is what its first request says.
            at = std::make_shared<KeyWatch>();
            for (auto& path : paths) at->keys.push_back({std::move(path), q.filter, q.tree, false});
            watches().push_back(at);
        }
        if (r->event) {
            std::lock_guard lk2(wait_mutex());
            r->event->set(false);
        }
        at->requests.push_back(r);
        look();
        if (g_waits) g_wanted.notify_one();
    }
    std::unique_lock lk(wait_mutex());
    if (q.async) return r->done ? S_ENUM_DIR : S_PENDING;
    Waiter waiter;
    while (!r->done) waiter.wait(lk, nullptr);
    return S_ENUM_DIR;
}

void end_key_watch(KeyWatch& w) {
    std::lock_guard lk(watch_mutex());
    for (auto& r : w.requests) finish(*r, S_CLEANUP);
    w.requests.clear();
}

}  // namespace pn
