// What stands for Windows' audio service and the one that looks for endpoints (kernel/src/registry.cpp). Programs need neither here, but
// some ask the service manager whether the service runs, and go no further if it does not: the sound settings, for one.
#include <windows.h>

namespace {

struct Service {
    SERVICE_STATUS_HANDLE handle;
    void say(DWORD now) {
        SERVICE_STATUS s{SERVICE_WIN32_SHARE_PROCESS, now, now == SERVICE_RUNNING ? DWORD{SERVICE_ACCEPT_STOP} : 0};
        SetServiceStatus(handle, &s);
    }
};

DWORD WINAPI control(DWORD what, DWORD, void*, void* context) {
    auto* s = static_cast<Service*>(context);
    if (what == SERVICE_CONTROL_STOP) s->say(SERVICE_STOPPED);
    return what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

}  // namespace

extern "C" void WINAPI PntServiceMain(DWORD, LPWSTR* arguments) {
    static Service services[2];  // one for each name
    Service* s = &services[!lstrcmpiW(arguments[0], L"Audiosrv")];
    s->handle = RegisterServiceCtrlHandlerExW(arguments[0], control, s);
    if (s->handle) s->say(SERVICE_RUNNING);
}
