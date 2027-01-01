// A thread with windows waits for messages and for objects at once: what is signaled goes to it at once, too, in its turn, and a pulse
// reaches it. Else who signals something and then asks for it itself gets it back (handover.cpp is about the other waits).
#include <windows.h>

#include <cstdio>

static HANDLE object, other, ready, taken, again, asked;
static int vain;
static bool is_mutex;
static volatile LONG order[3], place;

static HANDLE event(BOOL manual) { return CreateEventW(nullptr, manual, FALSE, nullptr); }

static void make_queue() {
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
}

static DWORD WINAPI waiter(void*) {
    make_queue();
    HANDLE both[2] = {other, object};
    for (int i = 0; i < 100; ++i) {
        WaitForSingleObject(again, 10000);
        SetEvent(ready);
        if (MsgWaitForMultipleObjectsEx(2, both, 5000, QS_ALLINPUT, 0) != WAIT_OBJECT_0 + 1) ++vain;
        WaitForSingleObject(asked, 10000);
        if (is_mutex) ReleaseMutex(object);
        SetEvent(taken);
    }
    return 0;
}

template <typename Signal>
static void look(const char* what, HANDLE o, bool mutex, Signal signal) {
    object = o, is_mutex = mutex, vain = 0;
    HANDLE t = CreateThread(nullptr, 0, waiter, nullptr, 0, nullptr);
    int back = 0;
    for (int i = 0; i < 100; ++i) {
        if (mutex) WaitForSingleObject(o, INFINITE);
        SetEvent(again);
        WaitForSingleObject(ready, 10000);
        Sleep(10);  // now it waits
        signal(o);
        if (WaitForSingleObject(o, 0) == WAIT_OBJECT_0) ++back, signal(o);
        SetEvent(asked);
        WaitForSingleObject(taken, 10000);
    }
    WaitForSingleObject(t, 10000);
    printf("%s: %d times back to who signaled it, %d waits with another end\n", what, back, vain);
    fflush(stdout);
}

static DWORD WINAPI in_turn(void* me) {
    make_queue();
    const LONG i = static_cast<LONG>(reinterpret_cast<LONG_PTR>(me));
    // The second one waits for the object alone: there is one queue for both kinds.
    const DWORD r = i == 2 ? WaitForSingleObject(object, 5000) : MsgWaitForMultipleObjectsEx(1, &object, 5000, QS_ALLINPUT, 0);
    if (r == WAIT_OBJECT_0) order[InterlockedIncrement(&place) - 1] = i;
    return 0;
}

static void three(HANDLE o, HANDLE (&t)[3]) {
    object = o, place = 0;
    for (LONG_PTR i = 0; i < 3; ++i) t[i] = CreateThread(nullptr, 0, in_turn, reinterpret_cast<void*>(i + 1), 0, nullptr), Sleep(100);
}

static DWORD WINAPI posts(void* to) {
    Sleep(100);
    PostThreadMessageW(static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(to)), WM_APP, 0, 0);
    return 0;
}

int main() {
    other = event(TRUE), ready = event(FALSE), taken = event(FALSE), again = event(FALSE), asked = event(FALSE);
    look("semaphore", CreateSemaphoreW(nullptr, 0, 100, nullptr), false, [](HANDLE h) { ReleaseSemaphore(h, 1, nullptr); });
    look("event", event(FALSE), false, [](HANDLE h) { SetEvent(h); });
    look("mutex", CreateMutexW(nullptr, FALSE, nullptr), true, [](HANDLE h) { ReleaseMutex(h); });

    HANDLE t[3], pulse = event(TRUE), turns = CreateSemaphoreW(nullptr, 0, 3, nullptr);
    three(pulse, t);
    PulseEvent(pulse);
    WaitForMultipleObjects(3, t, TRUE, 10000);
    printf("a pulse reaches %ld of 3\n", place);
    three(turns, t);
    for (int i = 0; i < 3; ++i) ReleaseSemaphore(turns, 1, nullptr), Sleep(100);
    WaitForMultipleObjects(3, t, TRUE, 10000);
    printf("one after the other: %ld %ld %ld\n", order[0], order[1], order[2]);

    // A message ends the wait, and its place goes with it: what is signaled later is still there.
    make_queue();
    CreateThread(nullptr, 0, posts, reinterpret_cast<void*>(static_cast<ULONG_PTR>(GetCurrentThreadId())), 0, nullptr);
    const DWORD message = MsgWaitForMultipleObjectsEx(1, &turns, 5000, QS_ALLINPUT, 0);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {}
    const DWORD late = MsgWaitForMultipleObjectsEx(1, &turns, 50, QS_ALLINPUT, 0);
    ReleaseSemaphore(turns, 1, nullptr);
    printf("a message: %lu, nothing: %lu, signaled after that: %lu\n", message, late, WaitForSingleObject(turns, 0));
}
