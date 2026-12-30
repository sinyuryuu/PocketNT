// The processor time of processes and threads is still known when they have ended, and a job's when its processes have. A short
// piece of work counts, too.
#include <windows.h>

#include <cstdio>

struct Times {
    ULONGLONG created = 0, ended = 0, used = 0;  // 100 ns
};

static ULONGLONG number(FILETIME t) { return ULONGLONG{t.dwHighDateTime} << 32 | t.dwLowDateTime; }

static Times of(HANDLE h, decltype(GetProcessTimes)* ask) {
    FILETIME created{}, ended{}, kernel{}, user{};
    ask(h, &created, &ended, &kernel, &user);
    return {number(created), number(ended), number(kernel) + number(user)};
}

static constexpr ULONGLONG kWork = 2'000'000;  // 0.2 s of a processor's time

static DWORD WINAPI work(void* until) {
    // A little more: Linux tells user and kernel time in steps of 10 ms, and splits a process' otherwise than its thread's.
    while (of(GetCurrentThread(), GetThreadTimes).used < kWork + 300'000) {}
    if (until) SetEvent(until), Sleep(INFINITE);
    return 0;
}

static void tell(const char* who, HANDLE h, const Times& before, decltype(GetProcessTimes)* ask) {
    const Times t = of(h, ask);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONG64 cycles = 0;
    ask == GetThreadTimes ? QueryThreadCycleTime(h, &cycles) : QueryProcessCycleTime(h, &cycles);
    printf("%s: time %d, cycles %d, created %d, ended %d\n", who, t.used >= kWork, cycles > 0, t.created && t.created == before.created, t.ended > t.created && t.ended <= number(now));
}

static void process(const char* who, const char* how, HANDLE done) {
    char program[MAX_PATH], line[MAX_PATH + 16];
    GetModuleFileNameA(nullptr, program, MAX_PATH);
    wsprintfA(line, "\"%s\" %s", program, how);
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION pi{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    CreateProcessA(nullptr, line, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    AssignProcessToJobObject(job, pi.hProcess);
    const Times before = of(pi.hProcess, GetProcessTimes);
    ResumeThread(pi.hThread);
    if (done) WaitForSingleObject(done, INFINITE), TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, INFINITE);
    tell(who, pi.hProcess, before, GetProcessTimes);
    JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION all{};
    while (QueryInformationJobObject(job, JobObjectBasicAndIoAccountingInformation, &all, sizeof all, nullptr) && all.BasicInfo.ActiveProcesses) Sleep(10);
    IO_COUNTERS io{};
    GetProcessIoCounters(pi.hProcess, &io);
    printf("  its job: time %d; has read %d, the job %d\n", ULONGLONG(all.BasicInfo.TotalUserTime.QuadPart + all.BasicInfo.TotalKernelTime.QuadPart) >= kWork,
           io.ReadOperationCount > 0, all.IoInfo.ReadOperationCount > 0);
}

int main(int argc, char** argv) {
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, L"times: done");
    if (argc > 1) return static_cast<int>(work(argv[1][0] == 'w' ? done : nullptr));
    process("a process that ended", "end", nullptr);
    process("one that was terminated", "wait", done);
    HANDLE thread = CreateThread(nullptr, 0, work, nullptr, CREATE_SUSPENDED, nullptr);
    const Times before = of(thread, GetThreadTimes);
    ResumeThread(thread);
    WaitForSingleObject(thread, INFINITE);
    tell("a thread that ended", thread, before, GetThreadTimes);
    ULONG64 from = 0, to = 0;
    int seen = 0;
    for (int i = 0; i < 10; ++i) {
        QueryThreadCycleTime(GetCurrentThread(), &from);
        for (volatile int n = 0; n < 100'000;) n = n + 1;
        QueryThreadCycleTime(GetCurrentThread(), &to);
        seen += to > from;
    }
    printf("short pieces of work that took cycles: %d of 10\n", seen);
}
