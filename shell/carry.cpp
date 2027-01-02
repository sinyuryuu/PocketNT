#include "carry.hpp"
#include "ui.hpp"
#include <ole2.h>
#include <shldisp.h>
#include <shlobj.h>
#include <string>
#include <vector>

namespace carry {

static bool there(const wchar_t *file) { return GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES; }

// The display presses the left button when it hears that the files are held here, and not before: the window below would get the click.
struct Source : IDropSource {
    int number;
    const wchar_t *list;
    volatile bool told = false;
    bool held = false;
    DWORD effect = ~0u;
    Source(int n, const wchar_t *l) : number(n), list(l) {}
    void tell(const std::wstring &more) { ui::to_android(L"carried", (std::to_wstring(number) + more).c_str()); }

    // Lives on the stack until the drag is over.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        const bool ours = id == IID_IUnknown || id == IID_IDropSource;
        *out = ours ? this : nullptr;
        return ours ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (!told) told = true, tell(L"");
        if (escape) return DRAGDROP_S_CANCEL;
        if (keys & MK_LBUTTON) return held = true, S_OK;
        if (!there(list)) return DRAGDROP_S_CANCEL;
        return held ? DRAGDROP_S_DROP : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD now) override {
        now &= DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        if (now != effect) effect = now, tell(L" " + std::to_wstring(now));
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }
};

// A drag begins when the mouse moves. This one starts while it may be still, or after the user has let go already.
static DWORD WINAPI nudge(void *source) {
    while (!static_cast<Source *>(source)->told)
        for (int by : {1, -1}) mouse_event(MOUSEEVENTF_MOVE, static_cast<DWORD>(by), 0, 0, 0), Sleep(20);
    return 0;
}

static std::vector<std::wstring> lines_of(const wchar_t *file) {
    std::vector<std::wstring> lines;
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return lines;
    std::wstring s(GetFileSize(h, nullptr) / sizeof(wchar_t), L'\0');
    DWORD got = 0;
    if (!ReadFile(h, s.data(), static_cast<DWORD>(s.size() * sizeof(wchar_t)), &got, nullptr)) got = 0;
    CloseHandle(h);
    s.resize(got / sizeof(wchar_t));
    for (size_t at = 0, end; at < s.size(); at = end + 1) {
        end = std::min(s.find(L'\n', at), s.size());
        if (end > at) lines.push_back(s.substr(at, end - at));
    }
    return lines;
}

// What the shell would look up for each file, which takes ten times as long.
struct Found : IFileSystemBindData {
    WIN32_FIND_DATAW is{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        const bool ours = id == IID_IUnknown || id == __uuidof(IFileSystemBindData);
        *out = ours ? this : nullptr;
        return ours ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE SetFindData(const WIN32_FIND_DATAW *d) override { return is = *d, S_OK; }
    HRESULT STDMETHODCALLTYPE GetFindData(WIN32_FIND_DATAW *d) override { return *d = is, S_OK; }

    bool look(const std::wstring &path) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return false;
        is = {};
        is.dwFileAttributes = a.dwFileAttributes;
        is.ftCreationTime = a.ftCreationTime, is.ftLastAccessTime = a.ftLastAccessTime, is.ftLastWriteTime = a.ftLastWriteTime;
        is.nFileSizeHigh = a.nFileSizeHigh, is.nFileSizeLow = a.nFileSizeLow;
        lstrcpynW(is.cFileName, path.c_str() + path.rfind(L'\\') + 1, MAX_PATH);
        return true;
    }
};

static IDataObject *files_of(const wchar_t *list) {
    std::vector<PIDLIST_ABSOLUTE> ids;
    Found found;
    IBindCtx *known = nullptr;
    if (SUCCEEDED(CreateBindCtx(0, &known))) {
        BIND_OPTS how{sizeof how, 0, STGM_CREATE, 0};
        known->SetBindOptions(&how);
        known->RegisterObjectParam(const_cast<wchar_t *>(STR_FILE_SYS_BIND_DATA), &found);
    }
    for (const std::wstring &path : lines_of(list)) {
        PIDLIST_ABSOLUTE id = nullptr;
        if (found.look(path) && SUCCEEDED(SHParseDisplayName(path.c_str(), known, &id, 0, nullptr))) ids.push_back(id);
    }
    if (known) known->Release();
    IShellItemArray *all = nullptr;
    IDataObject *data = nullptr;
    if (!ids.empty() && SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), const_cast<LPCITEMIDLIST *>(ids.data()), &all))) {
        if (FAILED(all->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) data = nullptr;
        all->Release();
    }
    for (PIDLIST_ABSOLUTE id : ids) CoTaskMemFree(id);
    return data;
}

// Who got them may still ask for more, and says so if it copies them in the background.
static void wait_for(IDataObject *data) {
    IDataObjectAsyncCapability *later = nullptr;
    if (FAILED(data->QueryInterface(IID_PPV_ARGS(&later)))) later = nullptr;
    const ULONGLONG start = GetTickCount64();
    for (BOOL busy = TRUE; busy || GetTickCount64() - start < 5000;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) TranslateMessage(&m), DispatchMessageW(&m);
        if (!later || FAILED(later->InOperation(&busy))) busy = FALSE;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
    }
    if (later) later->Release();
}

int run(int number, const wchar_t *list, bool mine) {
    SetProcessDPIAware();
    if (FAILED(OleInitialize(nullptr))) return 2;
    int result = 1;
    if (IDataObject *data = files_of(list)) {
        Source source(number, list);
        DWORD effect = 0;
        // Those of the computer outside are copied, and never moved: they are not ours.
        HANDLE nudger = CreateThread(nullptr, 0, nudge, &source, 0, nullptr);
        // It fails as long as others are still being copied that were dropped before. These are next, also when the user has let go already.
        HRESULT drag = E_FAIL;
        for (; FAILED(drag) && !source.told && there(list); Sleep(100)) drag = DoDragDrop(data, &source, DROPEFFECT_COPY | DROPEFFECT_LINK | (mine ? DROPEFFECT_MOVE : 0), &effect);
        result = drag == DRAGDROP_S_DROP ? 0 : 1;
        source.told = true;
        if (nudger) WaitForSingleObject(nudger, INFINITE), CloseHandle(nudger);
        DeleteFileW(list);
        if (!result) wait_for(data);
        data->Release();
    }
    DeleteFileW(list);
    OleUninitialize();
    return result;
}

}  // namespace carry
