// What is signaled goes at once to who waits for it, the longest first: a thread that signals something and then waits for it itself does
// not get it back, and a pulse reaches everybody who waits. A thread of Citrix's sensor channel releases a semaphore for the one that has
// made it, and then waits for the next release itself: it took the first one, too, and the other one waited for ever.
#include <windows.h>

#include <cstdio>

static HANDLE object, ready, taken, again;
static volatile LONG order[3], place;

static DWORD WINAPI waiter(void* mutex) {
    for (int i = 0; i < 200; ++i) {
        WaitForSingleObject(again, 10000);
        SetEvent(ready);
        if (WaitForSingleObject(object, 5000) != WAIT_OBJECT_0) printf("waited in vain\n");
        if (mutex) Sleep(1), ReleaseMutex(object);
        SetEvent(taken);
    }
    return 0;
}

template <typename Signal, typename Before>
static void look(const char* what, HANDLE o, bool mutex, Before before, Signal signal) {
    object = o;
    ready = CreateEventW(nullptr, FALSE, FALSE, nullptr), taken = CreateEventW(nullptr, FALSE, FALSE, nullptr),
    again = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, waiter, mutex ? o : nullptr, 0, nullptr);
    int back = 0;
    for (int i = 0; i < 200; ++i) {
        before();
        SetEvent(again);
        WaitForSingleObject(ready, 10000);
        Sleep(10);  // now it waits, also where threads are slow to start again
        signal();
        if (WaitForSingleObject(o, 0) == WAIT_OBJECT_0) ++back, signal();
        WaitForSingleObject(taken, 6000);
    }
    WaitForSingleObject(t, 10000);
    printf("%s: %d times back to who signaled it\n", what, back);
}

static DWORD WINAPI in_turn(void* me) {
    WaitForSingleObject(object, 5000);
    order[InterlockedIncrement(&place) - 1] = static_cast<LONG>(reinterpret_cast<LONG_PTR>(me));
    return 0;
}

static void three(const char* what, HANDLE o, void (*signal)(HANDLE)) {
    object = o, place = 0;
    HANDLE t[3];
    for (LONG_PTR i = 0; i < 3; ++i) t[i] = CreateThread(nullptr, 0, in_turn, reinterpret_cast<void*>(i + 1), 0, nullptr), Sleep(100);
    signal(o);
    printf("%s: %s", what, WaitForMultipleObjects(3, t, TRUE, 3000) == WAIT_OBJECT_0 ? "all three" : "not all");
    printf(", in the order %ld %ld %ld\n", order[0], order[1], order[2]);
}

static void CALLBACK called(void*, BOOLEAN) { SetEvent(taken); }

// The same when it is the pool that waits.
static void pool(const char* what, HANDLE o, void (*signal)(HANDLE)) {
    taken = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE wait;
    RegisterWaitForSingleObject(&wait, o, called, nullptr, INFINITE, WT_EXECUTEDEFAULT);
    int back = 0, calls = 0;
    for (int i = 0; i < 100; ++i) {
        Sleep(10);  // now it waits again
        signal(o);
        if (WaitForSingleObject(o, 0) == WAIT_OBJECT_0) ++back, signal(o);
        calls += WaitForSingleObject(taken, 5000) == WAIT_OBJECT_0;
    }
    UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    printf("the pool, %s: %d times back to who signaled it, %d calls\n", what, back, calls);
}

int main() {
    HANDLE s = CreateSemaphoreW(nullptr, 0, 100, nullptr), e = CreateEventW(nullptr, FALSE, FALSE, nullptr), m = CreateMutexW(nullptr, FALSE, nullptr),
           shared = CreateSemaphoreW(nullptr, 0, 100, L"PocketNT hand over");
    look("semaphore", s, false, [] {}, [=] { ReleaseSemaphore(s, 1, nullptr); });
    look("semaphore with a name", shared, false, [] {}, [=] { ReleaseSemaphore(shared, 1, nullptr); });
    look("event", e, false, [] {}, [=] { SetEvent(e); });
    look("mutex", m, true, [=] { WaitForSingleObject(m, INFINITE); }, [=] { ReleaseMutex(m); });
    three("a semaphore, one after the other", CreateSemaphoreW(nullptr, 0, 3, nullptr), [](HANDLE h) {
        for (int i = 0; i < 3; ++i) ReleaseSemaphore(h, 1, nullptr), Sleep(100);
    });
    HANDLE pulse = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    object = pulse, place = 0;
    HANDLE t[3];
    for (LONG_PTR i = 0; i < 3; ++i) t[i] = CreateThread(nullptr, 0, in_turn, reinterpret_cast<void*>(i + 1), 0, nullptr);
    Sleep(300);
    PulseEvent(pulse);
    printf("a pulse reaches all three: %d\n", WaitForMultipleObjects(3, t, TRUE, 1000) == WAIT_OBJECT_0);
    pool("semaphore", CreateSemaphoreW(nullptr, 0, 100, nullptr), [](HANDLE h) { ReleaseSemaphore(h, 1, nullptr); });
    pool("event", CreateEventW(nullptr, FALSE, FALSE, nullptr), [](HANDLE h) { SetEvent(h); });
}
