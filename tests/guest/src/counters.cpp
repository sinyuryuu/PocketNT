// The counters of "Processor Information", as Task Manager asks for them: several counters of all processors at once. Each has to
// be there for each processor, and what a busy thread does has to show.
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <stdio.h>
#include <stdlib.h>

int main() {
    const wchar_t* names[] = {L"% Processor Time", L"% Processor Utility", L"% Processor Performance", L"Processor Frequency"};
    PDH_HQUERY query;
    PDH_HCOUNTER all[4], sum[4];
    PdhOpenQueryW(nullptr, 0, &query);
    for (int i = 0; i < 4; ++i) {
        wchar_t path[100];
        wsprintfW(path, L"\\Processor Information(*)\\%s", names[i]);
        const LONG a = PdhAddEnglishCounterW(query, path, 0, &all[i]);
        wsprintfW(path, L"\\Processor Information(_Total)\\%s", names[i]);
        const LONG b = PdhAddEnglishCounterW(query, path, 0, &sum[i]);
        printf("%ls: added %lx %lx\n", names[i], a, b);
    }
    PdhCollectQueryData(query);
    volatile double x = 1;
    for (DWORD t = GetTickCount(); GetTickCount() - t < 1000;) x = x * 1.0000001 + 1;
    printf("collected %lx\n", PdhCollectQueryData(query));
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    for (int i = 0; i < 4; ++i) {
        DWORD size = 0, count = 0;
        PdhGetFormattedCounterArrayW(all[i], PDH_FMT_DOUBLE, &size, &count, nullptr);
        auto* v = static_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(malloc(size));
        const LONG s = PdhGetFormattedCounterArrayW(all[i], PDH_FMT_DOUBLE, &size, &count, v);
        DWORD good = 0;
        for (DWORD k = 0; k < count; ++k) good += v[k].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || v[k].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA;
        PDH_FMT_COUNTERVALUE one{};
        const LONG r = PdhGetFormattedCounterValue(sum[i], PDH_FMT_DOUBLE, nullptr, &one);
        printf("%ls: %lx, for each processor: %s, in all: %lx, %s\n", names[i], s, good >= si.dwNumberOfProcessors && good == count ? "yes" : "no", r, one.doubleValue > 0 ? "more than nothing" : "nothing");
    }
    return 0;
}
