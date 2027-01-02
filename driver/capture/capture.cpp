// pntcapture.dll: Windows.Graphics.Capture, with which programs record or share a window or the screen.
//
// On Windows a service decides who may, and the window manager gives each picture that it composes to the program. Neither is here, so
// programs get these classes instead of those in Windows' GraphicsCapture.dll (kernel/src/registry.cpp). A thread for each session asks the
// kernel for the picture whenever something has changed (driver/common/capture.hpp), and makes a texture of it on the program's own device.
// It never touches the device's context, which is the program's alone.
//
// The interfaces are those of Windows.Graphics.winmd, and what they do is in the documentation of Windows.Graphics.Capture. What is refused,
// and with which error, is as in Windows' own library.
#include "winrt.hpp"

#include <activation.h>
#include <asyncinfo.h>
#include <d3d11.h>
#include <objbase.h>
#include <winstring.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

#include "../common/capture.hpp"

using namespace capture;

namespace {

constexpr HRESULT kClosed = static_cast<HRESULT>(0x80000013);  // RO_E_CLOSED
constexpr wchar_t kSessionClass[] = L"Windows.Graphics.Capture.GraphicsCaptureSession", kItemClass[] = L"Windows.Graphics.Capture.GraphicsCaptureItem",
                  kPoolClass[] = L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", kFrameClass[] = L"Windows.Graphics.Capture.Direct3D11CaptureFrame",
                  kAccessClass[] = L"Windows.Graphics.Capture.GraphicsCaptureAccess";

// ---- objects ------------------------------------------------------------------------------

struct Lock {
    SRWLOCK l = SRWLOCK_INIT;
    void lock() { AcquireSRWLockExclusive(&l); }
    void unlock() { ReleaseSRWLockExclusive(&l); }
};
using Guard = std::lock_guard<Lock>;

template <typename T>
class Ref {
public:
    Ref() = default;
    Ref(T* p) : p_(p) {
        if (p) p->AddRef();
    }
    Ref(const Ref& r) : Ref(r.p_) {}
    Ref(Ref&& r) : p_(std::exchange(r.p_, nullptr)) {}
    ~Ref() {
        if (p_) p_->Release();
    }
    Ref& operator=(Ref r) { return std::swap(p_, r.p_), *this; }
    T* operator->() const { return p_; }
    T* get() const { return p_; }
    explicit operator bool() const { return p_; }
    T** put() { return *this = Ref(), &p_; }
    void** put_void() { return reinterpret_cast<void**>(put()); }
    HRESULT copy(T** out) const {
        if (!out) return E_POINTER;
        if (p_) p_->AddRef();
        return *out = p_, S_OK;
    }

private:
    T* p_ = nullptr;
};
template <typename T>
Ref<T> own(T* p) {  // what `new` gave, which has its first reference already
    Ref<T> r(p);
    if (p) p->Release();
    return r;
}

PNT_ID(kWeakReference, 0x00000037, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
PNT_ID(kWeakReferenceSource, 0x00000038, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
PNT_ID(kInspectable, 0xAF86E2E0, 0xB12D, 0x4C6A, 0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90);
PNT_ID(kActivationFactory, 0x00000035, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
PNT_ID(kAgileObject, 0x94EA2B94, 0xE9CC, 0x49E0, 0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90);
struct IWeak : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Resolve(REFIID id, IInspectable** out) = 0;
};
struct IWeakSource : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetWeakReference(IWeak** out) = 0;
};

// What weak references know of an object: whether it is there yet.
struct Life {
    std::atomic<ULONG> refs{1};  // to the object
    std::atomic<ULONG> known{1};
    bool take() {
        for (ULONG n = refs; n;)
            if (refs.compare_exchange_weak(n, n + 1)) return true;
        return false;
    }
    void drop() {
        if (!--known) delete this;
    }
};
class Weak final : public IWeak {
public:
    Weak(Life* life, IInspectable* object) : life_(life), object_(object) { ++life->known; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (!n) life_->drop(), delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, kWeakReference) && !IsEqualIID(id, kAgileObject)) return *out = nullptr, E_NOINTERFACE;
        return *out = static_cast<IWeak*>(this), AddRef(), S_OK;
    }
    HRESULT STDMETHODCALLTYPE Resolve(REFIID id, IInspectable** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!life_->take()) return S_OK;
        const HRESULT hr = object_->QueryInterface(id, reinterpret_cast<void**>(out));
        object_->Release();
        return hr;
    }

private:
    std::atomic<ULONG> refs_{1};
    Life* life_;
    IInspectable* object_;
};

// An object of a Windows Runtime class with the interfaces Is. It can be used from every thread.
template <typename First, typename... Is>
class Object : public First, public Is..., public IWeakSource {
public:
    explicit Object(const wchar_t* name) : name_(name) {}
    virtual ~Object() {
        if (IUnknown* m = marshal_) m->Release();
        life_->drop();
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++life_->refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --life_->refs;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (IsEqualIID(id, IID_IUnknown) || IsEqualIID(id, kInspectable) || IsEqualIID(id, kAgileObject)) *out = static_cast<First*>(this);
        else if (IsEqualIID(id, kWeakReferenceSource)) *out = static_cast<IWeakSource*>(this);
        else if (IsEqualIID(id, IID_IMarshal)) {
            if (!marshal_) {
                IUnknown *m = nullptr, *none = nullptr;
                if (HRESULT hr = CoCreateFreeThreadedMarshaler(static_cast<First*>(this), &m); FAILED(hr)) return hr;
                if (!marshal_.compare_exchange_strong(none, m)) m->Release();
            }
            return marshal_.load()->QueryInterface(id, out);
        } else *out = find(id);
        return *out ? AddRef(), S_OK : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* count, IID** out) override {
        if (!count || !out) return E_POINTER;
        const auto all = ids();
        *count = 0;
        *out = static_cast<IID*>(CoTaskMemAlloc(all.size() * sizeof(IID)));
        if (!*out) return E_OUTOFMEMORY;
        for (const IID* id : all) (*out)[(*count)++] = *id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* out) override { return WindowsCreateString(name_, lstrlenW(name_), out); }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* out) override { return out ? *out = BaseTrust, S_OK : E_POINTER; }
    HRESULT STDMETHODCALLTYPE GetWeakReference(IWeak** out) override {
        if (!out) return E_POINTER;
        *out = new (std::nothrow) Weak(life_, static_cast<First*>(this));
        return *out ? S_OK : E_OUTOFMEMORY;
    }

protected:
    virtual void* find(REFIID id) = 0;  // an interface of its own
    virtual std::vector<const IID*> ids() = 0;

private:
    const wchar_t* name_;
    Life* life_ = new Life;
    std::atomic<IUnknown*> marshal_{nullptr};
};

// Who is to be told of something.
class Event {
public:
    HRESULT add(IHandler* h, INT64* token) {
        if (!h || !token) return E_POINTER;
        Guard g(mu_);
        all_.push_back({*token = ++last_, h});
        return S_OK;
    }
    void remove(INT64 token) {
        Ref<IHandler> gone;  // released without the lock
        Guard g(mu_);
        for (auto i = all_.begin(); i != all_.end(); ++i)
            if (i->token == token) {
                std::swap(gone, i->handler);
                all_.erase(i);
                break;
            }
    }
    void raise(IInspectable* from) {
        std::vector<One> now;
        {
            Guard g(mu_);
            now = all_;
        }
        for (One& o : now) o.handler->Invoke(from, nullptr);
    }

private:
    struct One {
        INT64 token;
        Ref<IHandler> handler;
    };
    Lock mu_;
    INT64 last_ = 0;
    std::vector<One> all_;
};

// ---- what is recorded: a window or the screen ----------------------------------------------

PNT_ID(kSelf, 0x6C2F1F53, 0x93A0, 0x4B7B, 0x8D, 0x51, 0x1B, 0x0A, 0x7E, 0x52, 0xC9, 0x3E);  // an item of ours, and no other

class Item : public Object<IGraphicsCaptureItem> {
public:
    Item(HWND window, HMONITOR monitor) : Object(kItemClass), window_(window), monitor_(monitor) {
        if (window) thread_ = GetWindowThreadProcessId(window, nullptr), GetWindowTextW(window, name_, ARRAYSIZE(name_));
        else {
            MONITORINFOEXW m{};
            m.cbSize = sizeof m;
            GetMonitorInfoW(monitor, &m);
            const wchar_t* n = m.szDevice + lstrlenW(m.szDevice);
            while (n > m.szDevice && n[-1] >= L'0' && n[-1] <= L'9') --n;
            wsprintfW(name_, L"Display %s", n);
        }
        measure();
    }
    HWND window() const { return window_; }

    HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING* out) override { return WindowsCreateString(name_, lstrlenW(name_), out); }
    HRESULT STDMETHODCALLTYPE get_Size(SizeInt32* out) override {
        if (!out) return E_POINTER;
        Guard g(mu_);
        measure();
        return *out = size_, S_OK;
    }
    HRESULT STDMETHODCALLTYPE add_Closed(IHandler* handler, INT64* token) override;
    HRESULT STDMETHODCALLTYPE remove_Closed(INT64 token) override { return closed_.remove(token), S_OK; }

    // Whether it is still there. Who wants to know hears once that it is not.
    bool there() {
        if (!window_ || GetWindowThreadProcessId(window_, nullptr) == thread_) return true;
        if (!gone_.exchange(true)) closed_.raise(this);
        return false;
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kSelf)) return this;
        return IsEqualIID(id, kItem) ? static_cast<IGraphicsCaptureItem*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kItem}; }

private:
    void measure() {  // a window that is gone, or only an icon now, keeps the size that it had
        RECT r{};
        MONITORINFO m{};
        m.cbSize = sizeof m;
        if (window_ ? !IsIconic(window_) && GetWindowRect(window_, &r) : GetMonitorInfoW(monitor_, &m) && (r = m.rcMonitor, true))
            size_ = {std::max<INT32>(r.right - r.left, 1), std::max<INT32>(r.bottom - r.top, 1)};
    }
    HWND window_;
    HMONITOR monitor_;
    DWORD thread_ = 0;
    wchar_t name_[256] = L"";
    Lock mu_;
    SizeInt32 size_{1, 1};
    Event closed_;
    std::atomic<bool> gone_{false}, watched_{false};
};

// Looks after the windows whose end somebody wants to hear of, as long as there are any.
Lock g_watched_mu;
std::vector<Ref<IWeak>> g_watched;
DWORD WINAPI watch(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Sleep(200);
        std::vector<Ref<IWeak>> all, left;
        {
            Guard g(g_watched_mu);
            all = g_watched;
        }
        for (auto& w : all) {
            Ref<IInspectable> item;
            w->Resolve(kSelf, item.put());
            if (!item || !static_cast<Item*>(reinterpret_cast<void*>(item.get()))->there()) left.push_back(w);
        }
        Guard g(g_watched_mu);
        std::erase_if(g_watched, [&](auto& w) { return std::any_of(left.begin(), left.end(), [&](auto& l) { return l.get() == w.get(); }); });
        if (g_watched.empty()) break;
    }
    CoUninitialize();
    return 0;
}
HRESULT Item::add_Closed(IHandler* handler, INT64* token) {
    if (HRESULT hr = closed_.add(handler, token); FAILED(hr)) return hr;
    if (!window_ || watched_.exchange(true)) return S_OK;
    Ref<IWeak> w;
    GetWeakReference(w.put());
    Guard g(g_watched_mu);
    g_watched.push_back(w);
    if (g_watched.size() == 1)
        if (HANDLE t = CreateThread(nullptr, 0, watch, nullptr, 0, nullptr)) CloseHandle(t);
    return S_OK;
}

// ---- pictures -----------------------------------------------------------------------------

// The parts of a frame that are new, as Windows' collections have them: one or none.
struct IIterator : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Current(RectInt32* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 room, RectInt32* to, UINT32* count) = 0;
};
struct IIterable : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE First(IIterator** out) = 0;
};
struct IVectorView : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 i, RectInt32* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(RectInt32 what, UINT32* i, boolean* found) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 from, UINT32 room, RectInt32* to, UINT32* count) = 0;
};
// Of Windows.Graphics.RectInt32: the identifiers follow from the names of the two types.
PNT_ID(kRectView, 0x4F5E243F, 0x3812, 0x5200, 0xB7, 0x0C, 0x30, 0xDC, 0xFC, 0x61, 0x71, 0x7B);
PNT_ID(kRectIterable, 0xD6222360, 0xB82E, 0x5EED, 0x9E, 0xAB, 0x2E, 0x27, 0x5B, 0x36, 0xE4, 0x7E);
PNT_ID(kRectIterator, 0x1ABDF3F6, 0x23F1, 0x55AD, 0xBA, 0xBD, 0xF4, 0xCD, 0x90, 0x84, 0x06, 0xE7);

class RectIterator : public Object<IIterator> {
public:
    explicit RectIterator(RectInt32 r) : Object(L"Windows.Foundation.Collections.IIterator`1<Windows.Graphics.RectInt32>"), r_(r), left_(r.Width > 0) {}
    HRESULT STDMETHODCALLTYPE get_Current(RectInt32* out) override { return !left_ ? E_BOUNDS : (*out = r_, S_OK); }
    HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean* out) override { return *out = left_, S_OK; }
    HRESULT STDMETHODCALLTYPE MoveNext(boolean* out) override { return left_ = false, *out = false, S_OK; }
    HRESULT STDMETHODCALLTYPE GetMany(UINT32 room, RectInt32* to, UINT32* count) override {
        *count = room && left_;
        if (*count) *to = r_, left_ = false;
        return S_OK;
    }

protected:
    void* find(REFIID id) override { return IsEqualIID(id, kRectIterator) ? static_cast<IIterator*>(this) : nullptr; }
    std::vector<const IID*> ids() override { return {&kRectIterator}; }

private:
    RectInt32 r_;
    bool left_;
};
class RectView : public Object<IVectorView, IIterable> {
public:
    explicit RectView(RectInt32 r) : Object(L"Windows.Foundation.Collections.IVectorView`1<Windows.Graphics.RectInt32>"), r_(r), size_(r.Width > 0) {}
    HRESULT STDMETHODCALLTYPE GetAt(UINT32 i, RectInt32* out) override { return i >= size_ ? E_BOUNDS : (*out = r_, S_OK); }
    HRESULT STDMETHODCALLTYPE get_Size(UINT32* out) override { return *out = size_, S_OK; }
    HRESULT STDMETHODCALLTYPE IndexOf(RectInt32 what, UINT32* i, boolean* found) override {
        return *i = 0, *found = size_ && !std::memcmp(&what, &r_, sizeof r_), S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMany(UINT32 from, UINT32 room, RectInt32* to, UINT32* count) override {
        *count = room && from < size_;
        if (*count) *to = r_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE First(IIterator** out) override { return (*out = new (std::nothrow) RectIterator(r_)) ? S_OK : E_OUTOFMEMORY; }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kRectView)) return static_cast<IVectorView*>(this);
        return IsEqualIID(id, kRectIterable) ? static_cast<IIterable*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kRectView, &kRectIterable}; }

private:
    RectInt32 r_;
    UINT32 size_;
};

// How many frames of a pool are with the program, until it makes the pool anew.
struct Buffers {
    std::atomic<int> refs{1}, out{0};
    HANDLE freed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ULONG AddRef() { return ++refs; }
    ULONG Release() {
        const int n = --refs;
        if (!n) CloseHandle(freed), delete this;
        return n;
    }
};

class Frame : public Object<IDirect3D11CaptureFrame, IDirect3D11CaptureFrame2, IDirect3D11CaptureFrame3, IClosable> {
public:
    Frame(Ref<IDirect3DSurface> surface, INT64 time, SizeInt32 size, RectInt32 dirty, INT32 mode, Ref<Buffers> buffers)
        : Object(kFrameClass), surface_(std::move(surface)), time_(time), size_(size), dirty_(dirty), mode_(mode), buffers_(std::move(buffers)) {
        ++buffers_->out;
    }
    ~Frame() override { Close(); }
    HRESULT STDMETHODCALLTYPE get_Surface(IDirect3DSurface** out) override {
        Guard g(mu_);
        return !surface_ ? kClosed : surface_.copy(out);
    }
    HRESULT STDMETHODCALLTYPE get_SystemRelativeTime(INT64* out) override { return get(time_, out); }
    HRESULT STDMETHODCALLTYPE get_ContentSize(SizeInt32* out) override { return get(size_, out); }
    HRESULT STDMETHODCALLTYPE get_DirtyRegions(IInspectable** out) override {
        if (!out) return E_POINTER;
        return (*out = static_cast<IVectorView*>(new (std::nothrow) RectView(dirty_))) ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_DirtyRegionMode(INT32* out) override { return get(mode_, out); }
    HRESULT STDMETHODCALLTYPE get_ConfigurationIteration(UINT64* out) override { return get(UINT64(0), out); }
    HRESULT STDMETHODCALLTYPE Close() override {
        Ref<IDirect3DSurface> gone;
        {
            Guard g(mu_);
            std::swap(gone, surface_);
        }
        if (gone) --buffers_->out, SetEvent(buffers_->freed);
        return S_OK;
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kFrame)) return static_cast<IDirect3D11CaptureFrame*>(this);
        if (IsEqualIID(id, kFrame2)) return static_cast<IDirect3D11CaptureFrame2*>(this);
        if (IsEqualIID(id, kFrame3)) return static_cast<IDirect3D11CaptureFrame3*>(this);
        return IsEqualIID(id, kClosable) ? static_cast<IClosable*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kFrame, &kFrame2, &kFrame3, &kClosable}; }

private:
    template <typename T>
    HRESULT get(const T& v, T* out) {
        if (!out) return E_POINTER;
        Guard g(mu_);
        return !surface_ ? kClosed : (*out = v, S_OK);
    }
    Lock mu_;
    Ref<IDirect3DSurface> surface_;
    INT64 time_;
    SizeInt32 size_;
    RectInt32 dirty_;
    INT32 mode_;
    Ref<Buffers> buffers_;
};

// ---- the pool of frames -------------------------------------------------------------------

Ref<IDispatcherQueue> queue_of_thread() {
    Ref<IDispatcherQueue> q;
    Ref<IDispatcherQueueStatics> statics;
    HSTRING name = nullptr;
    WindowsCreateString(L"Windows.System.DispatcherQueue", 30, &name);
    static const auto get = reinterpret_cast<HRESULT(WINAPI*)(HSTRING, REFIID, void**)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"combase.dll"), "RoGetActivationFactory")));
    if (get && SUCCEEDED(get(name, kDispatcherQueueStatics, statics.put_void()))) statics->GetForCurrentThread(q.put());
    WindowsDeleteString(name);
    return q;
}

constexpr DXGI_FORMAT kBgra = DXGI_FORMAT_B8G8R8A8_UNORM, kRgba = DXGI_FORMAT_R8G8B8A8_UNORM, kHalf = DXGI_FORMAT_R16G16B16A16_FLOAT;

class Pool : public Object<IDirect3D11CaptureFramePool, IClosable> {
public:
    Pool() : Object(kPoolClass) {}
    ~Pool() override { Close(); }
    HRESULT start(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size, bool own_thread) {
        if (HRESULT hr = set(device, format, buffers, size); FAILED(hr)) return hr;
        if (own_thread) return S_OK;
        // Frames are told of on this thread: by its queue, or else by its messages.
        queue_ = queue_of_thread();
        if (queue_) return S_OK;
        static const bool made = [] {
            WNDCLASSW c{};
            c.lpfnWndProc = told;
            c.hInstance = GetModuleHandleW(L"pntcapture.dll");
            c.lpszClassName = kTold;
            return RegisterClassW(&c) != 0;
        }();
        if (made) window_ = CreateWindowExW(0, kTold, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(L"pntcapture.dll"), nullptr);
        return window_ ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    struct Form {
        Ref<ID3D11Device> device;
        DXGI_FORMAT format{};
        int count = 0;
        SizeInt32 size{};
        Ref<Buffers> buffers;
        UINT64 version = 0;
    };
    bool form(Form& f) {  // false: closed
        Guard g(mu_);
        return f = form_, !closed_;
    }
    bool give(Ref<Frame> frame, UINT64 version) {
        {
            Guard g(mu_);
            if (closed_ || version != form_.version) return false;
            ready_.push_back(std::move(frame));
        }
        if (queue_) {
            Ref<IDispatcherQueueHandler> h = own<IDispatcherQueueHandler>(new Tell(this));
            boolean done;
            queue_->TryEnqueue(h.get(), &done);
        } else if (window_) {
            AddRef();
            if (!PostMessageW(window_, WM_APP, 0, reinterpret_cast<LPARAM>(this))) Release();
        } else tell();
        return true;
    }

    HRESULT STDMETHODCALLTYPE Recreate(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size) override {
        return set(device, format, buffers, size);
    }
    HRESULT STDMETHODCALLTYPE TryGetNextFrame(IDirect3D11CaptureFrame** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        Guard g(mu_);
        if (closed_) return kClosed;
        if (ready_.empty()) return S_OK;
        Ref<Frame> f = std::move(ready_.front());
        ready_.pop_front();
        f->AddRef();
        return *out = f.get(), S_OK;
    }
    HRESULT STDMETHODCALLTYPE add_FrameArrived(IHandler* handler, INT64* token) override {
        {
            Guard g(mu_);
            if (closed_) return kClosed;
        }
        return handler ? arrived_.add(handler, token) : static_cast<HRESULT>(0x8000001C);
    }
    HRESULT STDMETHODCALLTYPE remove_FrameArrived(INT64 token) override { return arrived_.remove(token), S_OK; }
    HRESULT STDMETHODCALLTYPE CreateCaptureSession(IGraphicsCaptureItem* item, IGraphicsCaptureSession** out) override;
    HRESULT STDMETHODCALLTYPE get_DispatcherQueue(IDispatcherQueue** out) override {
        Guard g(mu_);
        return closed_ ? kClosed : queue_.copy(out);
    }
    HRESULT STDMETHODCALLTYPE Close() override {
        std::deque<Ref<Frame>> gone;
        Form form;
        {
            Guard g(mu_);
            if (std::exchange(closed_, true)) return S_OK;
            std::swap(gone, ready_);
            std::swap(form, form_);
        }
        if (form.buffers) SetEvent(form.buffers->freed);
        // Only the thread that made a window can destroy it.
        if (window_ && !PostMessageW(window_, WM_APP + 1, 0, 0)) window_ = nullptr;
        return S_OK;
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kFramePool)) return static_cast<IDirect3D11CaptureFramePool*>(this);
        return IsEqualIID(id, kClosable) ? static_cast<IClosable*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kFramePool, &kClosable}; }

private:
    static constexpr wchar_t kTold[] = L"PocketNT capture";
    struct Tell : IDispatcherQueueHandler {
        explicit Tell(Pool* p) : pool(p) {}
        virtual ~Tell() = default;
        std::atomic<ULONG> refs{1};
        Ref<Pool> pool;
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG n = --refs;
            if (!n) delete this;
            return n;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
            if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, kDispatcherQueueHandler) && !IsEqualIID(id, kAgileObject)) return *out = nullptr, E_NOINTERFACE;
            return *out = this, AddRef(), S_OK;
        }
        HRESULT STDMETHODCALLTYPE Invoke() override { return pool->tell(), S_OK; }
    };
    static LRESULT CALLBACK told(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        if (m == WM_APP) {
            auto* p = reinterpret_cast<Pool*>(lp);
            p->tell();
            return p->Release(), 0;
        }
        if (m == WM_APP + 1) return DestroyWindow(w), 0;
        return DefWindowProcW(w, m, wp, lp);
    }
    void tell() {
        {
            Guard g(mu_);
            if (closed_) return;
        }
        arrived_.raise(static_cast<IDirect3D11CaptureFramePool*>(this));
    }
    HRESULT set(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size) {
        {
            Guard g(mu_);
            if (closed_) return kClosed;
        }
        if (!device || size.Width <= 0 || size.Height <= 0 || buffers > 64) return E_INVALIDARG;
        if (format != kBgra && format != kRgba && format != kHalf) return E_INVALIDARG;
        Ref<IDirect3DDxgiInterfaceAccess> access;
        if (HRESULT hr = device->QueryInterface(kDxgiInterfaceAccess, access.put_void()); FAILED(hr)) return hr;
        Form f;
        if (HRESULT hr = access->GetInterface(__uuidof(ID3D11Device), f.device.put_void()); FAILED(hr)) return hr;
        f.format = static_cast<DXGI_FORMAT>(format), f.count = std::max(buffers, 1), f.size = size;
        f.buffers = own(new Buffers);
        std::deque<Ref<Frame>> gone;
        Guard g(mu_);
        f.version = form_.version + 1;
        std::swap(form_, f);
        std::swap(gone, ready_);
        if (f.buffers) SetEvent(f.buffers->freed);
        return S_OK;
    }

    Lock mu_;
    Form form_;
    bool closed_ = false;
    std::deque<Ref<Frame>> ready_;
    Event arrived_;
    Ref<IDispatcherQueue> queue_;
    HWND window_ = nullptr;
};

// ---- recording ----------------------------------------------------------------------------

// What the thread of a session needs, which goes on without the session object for a moment.
struct Work {
    std::atomic<int> refs{1};
    Ref<Item> item;
    Ref<Pool> pool;
    std::atomic<bool> stop{false}, cursor{true};
    std::atomic<INT64> interval{0};  // in units of 100 ns
    std::atomic<INT32> mode{0};
    ULONG AddRef() { return ++refs; }
    ULONG Release() {
        const int n = --refs;
        if (!n) delete this;
        return n;
    }
};

// A picture in memory that GDI can draw on, too.
struct Sheet {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    DWORD* bits = nullptr;
    UINT32 room = 0;
    int w = 0, h = 0;
    Sheet() = default;
    Sheet(const Sheet&) = delete;
    ~Sheet() { drop(); }
    void swap(Sheet& s) { std::swap(dc, s.dc), std::swap(bitmap, s.bitmap), std::swap(bits, s.bits), std::swap(room, s.room), std::swap(w, s.w), std::swap(h, s.h); }
    void drop() {
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        dc = nullptr, bitmap = nullptr, bits = nullptr, room = 0;
    }
    bool fit(int width, int height) {
        if (bits && w == width && h == height) return true;
        drop();
        BITMAPINFO info{};
        info.bmiHeader = {sizeof info.bmiHeader, width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
        if (!bitmap || !bits) return drop(), false;
        SelectObject(dc, bitmap);
        w = width, h = height, room = UINT32(width) * height;
        return true;
    }
};

// The pointer as it is to be in the picture.
struct Pointer {
    HCURSOR shape = nullptr;
    POINT at{};
    bool operator==(const Pointer& p) const { return shape == p.shape && (!shape || (at.x == p.at.x && at.y == p.at.y)); }
};
Pointer pointer_over(HWND window, const Picture& p) {
    CURSORINFO c{};
    c.cbSize = sizeof c;
    if (!GetCursorInfo(&c) || !(c.flags & CURSOR_SHOWING) || !c.hCursor) return {};
    const POINT at{c.ptScreenPos.x - p.left, c.ptScreenPos.y - p.top};
    if (at.x < 0 || at.y < 0 || at.x >= p.width || at.y >= p.height) return {};
    if (window && GetAncestor(WindowFromPoint(c.ptScreenPos), GA_ROOT) != window) return {};
    return {c.hCursor, at};
}

// Draws it, and gives back what was there.
class DrawnPointer {
public:
    DrawnPointer(Sheet& s, const Pointer& p) : s_(s) {
        ICONINFO i{};
        const HCURSOR shape = p.shape;
        if (!shape || !GetIconInfo(shape, &i)) return;
        BITMAP b{};
        GetObjectW(i.hbmColor ? i.hbmColor : i.hbmMask, sizeof b, &b);
        const int w = b.bmWidth, h = i.hbmColor ? b.bmHeight : b.bmHeight / 2, x = p.at.x - int(i.xHotspot), y = p.at.y - int(i.yHotspot);
        if (i.hbmColor) DeleteObject(i.hbmColor);
        if (i.hbmMask) DeleteObject(i.hbmMask);
        r_ = {std::max(x, 0), std::max(y, 0), std::min(x + w, s.w), std::min(y + h, s.h)};
        if (r_.left >= r_.right || r_.top >= r_.bottom) {
            r_ = {};
            return;
        }
        for (int row = r_.top; row < r_.bottom; ++row) kept_.insert(kept_.end(), s.bits + size_t(row) * s.w + r_.left, s.bits + size_t(row) * s.w + r_.right);
        DrawIconEx(s.dc, x, y, shape, w, h, 0, nullptr, DI_NORMAL);
        GdiFlush();
        for (int row = r_.top; row < r_.bottom; ++row)
            for (int col = r_.left; col < r_.right; ++col) s.bits[size_t(row) * s.w + col] |= 0xFF000000u;
    }
    ~DrawnPointer() {
        const size_t n = r_.right - r_.left;
        for (int row = r_.top; row < r_.bottom; ++row)
            std::memcpy(s_.bits + size_t(row) * s_.w + r_.left, kept_.data() + n * (row - r_.top), n * 4);
    }
    const RECT& rect() const { return r_; }

private:
    Sheet& s_;
    RECT r_{};
    std::vector<DWORD> kept_;
};

// Where two pictures of one size differ.
RECT difference(const Sheet& a, const Sheet& b) {
    const int w = a.w;
    int top = 0, bottom = a.h;
    auto same = [&](int y) { return !std::memcmp(a.bits + size_t(y) * w, b.bits + size_t(y) * w, size_t(w) * 4); };
    while (top < bottom && same(top)) ++top;
    if (top == bottom) return {};
    while (same(bottom - 1)) --bottom;
    int left = w, right = 0;
    for (int y = top; y < bottom; ++y) {
        const DWORD *p = a.bits + size_t(y) * w, *q = b.bits + size_t(y) * w;
        for (int x = 0; x < left; ++x)
            if (p[x] != q[x]) left = x;
        for (int x = w; x > right; --x)
            if (p[x - 1] != q[x - 1]) right = x;
    }
    return {left, top, right, bottom};
}
RECT both(const RECT& a, const RECT& b) {
    RECT r;
    return UnionRect(&r, &a, &b), r;
}

// The numbers of 0 to 255 as light, in 16 bits: 1.0 is the white of the screen.
const WORD* halves() {
    static WORD all[256];
    static const bool made = [] {
        for (int i = 1; i < 256; ++i) {
            const float v = i / 255.f, light = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
            DWORD bits;
            std::memcpy(&bits, &light, 4);
            all[i] = WORD((bits + 0x1000 - (112u << 23)) >> 13);  // all of them are large enough for a usual one
        }
        return true;
    }();
    (void)made;
    return all;
}

// A texture of the pool's size with the upper left of the picture, and nothing where the picture has an end.
Ref<IDirect3DSurface> surface_of(const Pool::Form& f, const Sheet& s, std::vector<BYTE>& scratch) {
    const UINT w = f.size.Width, h = f.size.Height, unit = f.format == kHalf ? 8 : 4;
    const UINT across = std::min<UINT>(w, s.w), down = std::min<UINT>(h, s.h);
    D3D11_SUBRESOURCE_DATA data{s.bits, UINT(s.w) * 4, 0};
    if (f.format != kBgra || across < w || down < h) {
        scratch.assign(size_t(w) * h * unit, 0);
        for (UINT y = 0; y < down; ++y) {
            const DWORD* from = s.bits + size_t(y) * s.w;
            BYTE* to = scratch.data() + size_t(y) * w * unit;
            if (f.format == kBgra) std::memcpy(to, from, size_t(across) * 4);
            else if (f.format == kRgba)
                for (UINT x = 0; x < across; ++x) reinterpret_cast<DWORD*>(to)[x] = (from[x] & 0xFF00FF00u) | (from[x] >> 16 & 255) | (from[x] & 255) << 16;
            else
                for (UINT x = 0; x < across; ++x) {
                    const WORD* light = halves();
                    WORD* p = reinterpret_cast<WORD*>(to) + x * 4;
                    p[0] = light[from[x] >> 16 & 255], p[1] = light[from[x] >> 8 & 255], p[2] = light[from[x] & 255], p[3] = 0x3C00;
                }
        }
        data = {scratch.data(), w * unit, 0};
    }
    D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f.format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    Ref<ID3D11Texture2D> texture;
    Ref<IDXGISurface> dxgi;
    Ref<IInspectable> made;
    Ref<IDirect3DSurface> surface;
    static const auto wrap = reinterpret_cast<HRESULT(WINAPI*)(IDXGISurface*, IInspectable**)>(
        reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"d3d11.dll"), "CreateDirect3D11SurfaceFromDXGISurface")));
    if (wrap && SUCCEEDED(f.device->CreateTexture2D(&d, &data, texture.put())) && SUCCEEDED(texture->QueryInterface(__uuidof(IDXGISurface), dxgi.put_void())) &&
        SUCCEEDED(wrap(dxgi.get(), made.put())))
        made->QueryInterface(kDirect3DSurface, surface.put_void());
    return surface;
}

INT64 ticks() {  // the time since the computer started, in units of 100 ns
    static const INT64 second = [] {
        LARGE_INTEGER f;
        return QueryPerformanceFrequency(&f), f.QuadPart;
    }();
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return n.QuadPart / second * 10000000 + n.QuadPart % second * 10000000 / second;
}

DWORD WINAPI record(void* p) {
    Ref<Work> work = own(static_cast<Work*>(p));
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HANDLE device = CreateFileW(L"\\\\.\\PntCapture", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    Sheet now, last;  // as it is, and as the last frame had it; without the pointer
    std::vector<BYTE> scratch;
    Pointer shown;
    RECT shown_at{};
    Picture have{};
    UINT64 version = 0;
    INT64 next = 0;
    bool first = true;
    while (device != INVALID_HANDLE_VALUE && !work->stop) {
        // No faster than the screen of a PC.
        if (const INT64 wait = next - ticks(); wait > 10000) Sleep(DWORD(std::min<INT64>(wait / 10000, 100)));
        if (next - ticks() > 10000) continue;
        Pool::Form form;
        if (!work->pool->form(form)) break;
        if (form.buffers->out >= form.count) {  // the program has them all: the next frame has what there is when it gives one back
            WaitForSingleObject(form.buffers->freed, 100);
            continue;
        }
        const bool anew = first || form.version != version;
        const Request ask{UINT64(reinterpret_cast<UINT_PTR>(work->item->window())), anew ? 0 : have.number, UINT64(reinterpret_cast<UINT_PTR>(now.bits)), now.room,
                          work->cursor && !anew ? 30u : 100u};
        Picture got{};
        DWORD n = 0;
        if (!DeviceIoControl(device, kRead, const_cast<Request*>(&ask), sizeof ask, &got, sizeof got, &n, nullptr)) break;
        const INT64 taken = ticks();
        if (got.state == kGone) {
            work->item->there();
            break;
        }
        if (got.state == kHidden) {
            Sleep(50);
            continue;
        }
        if (got.state == kSame && first) continue;
        if (got.state == kNew && (now.w != got.width || now.h != got.height)) {
            if (!now.fit(got.width, got.height)) break;
            continue;
        }
        const bool copied = got.state == kNew;
        if (!copied) got = have;
        Sheet& sheet = copied ? now : last;
        const Pointer pointer = work->cursor ? pointer_over(work->item->window(), got) : Pointer{};
        RECT dirty{};
        if (anew || got.width != have.width || got.height != have.height) dirty = {0, 0, got.width, got.height};
        else if (copied) dirty = difference(now, last);
        have = got;
        const bool moved = !(pointer == shown);
        if (IsRectEmpty(&dirty) && !moved) continue;

        Ref<IDirect3DSurface> surface;
        {
            DrawnPointer drawn(sheet, pointer);
            if (moved) dirty = both(both(dirty, shown_at), drawn.rect());
            shown = pointer, shown_at = drawn.rect();
            surface = surface_of(form, sheet, scratch);
        }
        if (!surface) break;  // the device is lost
        if (copied) now.swap(last);
        if (now.w != last.w || now.h != last.h) now.fit(last.w, last.h);
        next = taken + std::max<INT64>(work->interval, 160000);
        first = false, version = form.version;
        Ref<Frame> frame = own(new Frame(surface, taken, {got.width, got.height}, {dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top}, work->mode, form.buffers));
        if (!work->stop) work->pool->give(std::move(frame), form.version);
    }
    if (device != INVALID_HANDLE_VALUE) CloseHandle(device);
    work = {};
    CoUninitialize();
    return 0;
}

class Session : public Object<IGraphicsCaptureSession, IGraphicsCaptureSession2, IGraphicsCaptureSession3, IGraphicsCaptureSession4, IGraphicsCaptureSession5,
                              IGraphicsCaptureSession6, IGraphicsCaptureSession7, IClosable> {
public:
    Session(Ref<Item> item, Ref<Pool> pool) : Object(kSessionClass) { work_->item = std::move(item), work_->pool = std::move(pool); }
    ~Session() override { Close(); }
    HRESULT STDMETHODCALLTYPE StartCapture() override {
        Pool::Form form;
        if (work_->stop || !work_->pool->form(form)) return kClosed;
        if (started_.exchange(true)) return S_OK;
        work_->AddRef();
        const HANDLE t = CreateThread(nullptr, 0, record, work_.get(), 0, nullptr);
        if (!t) return work_->Release(), HRESULT_FROM_WIN32(GetLastError());
        return CloseHandle(t), S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsCursorCaptureEnabled(boolean* out) override { return get(work_->cursor.load(), out); }
    HRESULT STDMETHODCALLTYPE put_IsCursorCaptureEnabled(boolean v) override { return put(work_->cursor, v != 0); }
    // The yellow frame around what is recorded. There is none here, whatever is asked for.
    HRESULT STDMETHODCALLTYPE get_IsBorderRequired(boolean* out) override { return get(border_.load(), out); }
    HRESULT STDMETHODCALLTYPE put_IsBorderRequired(boolean v) override { return put(border_, v != 0); }
    HRESULT STDMETHODCALLTYPE get_DirtyRegionMode(INT32* out) override { return get(work_->mode.load(), out); }
    HRESULT STDMETHODCALLTYPE put_DirtyRegionMode(INT32 v) override { return v < 0 || v > 1 ? E_INVALIDARG : put(work_->mode, v); }
    HRESULT STDMETHODCALLTYPE get_MinUpdateInterval(INT64* out) override { return get(work_->interval.load(), out); }
    HRESULT STDMETHODCALLTYPE put_MinUpdateInterval(INT64 v) override { return v < 0 ? E_INVALIDARG : put(work_->interval, v); }
    HRESULT STDMETHODCALLTYPE get_IncludeSecondaryWindows(boolean* out) override { return get(others_.load(), out); }
    HRESULT STDMETHODCALLTYPE put_IncludeSecondaryWindows(boolean v) override { return put(others_, v != 0); }
    HRESULT STDMETHODCALLTYPE get_ConfigurationIteration(UINT64* out) override { return get(0, out); }
    HRESULT STDMETHODCALLTYPE Close() override { return work_->stop = true, S_OK; }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kSession)) return static_cast<IGraphicsCaptureSession*>(this);
        if (IsEqualIID(id, kSession2)) return static_cast<IGraphicsCaptureSession2*>(this);
        if (IsEqualIID(id, kSession3)) return static_cast<IGraphicsCaptureSession3*>(this);
        if (IsEqualIID(id, kSession4)) return static_cast<IGraphicsCaptureSession4*>(this);
        if (IsEqualIID(id, kSession5)) return static_cast<IGraphicsCaptureSession5*>(this);
        if (IsEqualIID(id, kSession6)) return static_cast<IGraphicsCaptureSession6*>(this);
        if (IsEqualIID(id, kSession7)) return static_cast<IGraphicsCaptureSession7*>(this);
        return IsEqualIID(id, kClosable) ? static_cast<IClosable*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kSession, &kSession2, &kSession3, &kSession4, &kSession5, &kSession6, &kSession7, &kClosable}; }

private:
    template <typename T, typename V>
    HRESULT get(V v, T* out) {
        if (!out) return E_POINTER;
        return work_->stop ? kClosed : (*out = static_cast<T>(v), S_OK);
    }
    template <typename T, typename V>
    HRESULT put(std::atomic<T>& to, V v) {
        return work_->stop ? kClosed : (to = v, S_OK);
    }
    Ref<Work> work_ = own(new Work);
    std::atomic<bool> started_{false}, border_{true}, others_{false};
};

HRESULT Pool::CreateCaptureSession(IGraphicsCaptureItem* item, IGraphicsCaptureSession** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    {
        Guard g(mu_);
        if (closed_) return kClosed;
    }
    void* self = nullptr;
    if (!item || FAILED(item->QueryInterface(kSelf, &self))) return E_INVALIDARG;
    *out = new (std::nothrow) Session(own(static_cast<Item*>(self)), this);
    return *out ? S_OK : E_OUTOFMEMORY;
}

// ---- asking for leave ---------------------------------------------------------------------

// Programs ask whether they may leave the border away or record without the picker. A desktop program always may: the answer is there at once.
struct IAccessHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable* operation, INT32 status) = 0;
};
struct IAccessOperation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IAccessHandler* h) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IAccessHandler** out) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(INT32* out) = 0;
};
PNT_ID(kAccessOperation, 0x827CAF42, 0x5FE6, 0x5B5B, 0x84, 0xCE, 0xC4, 0x48, 0x34, 0x13, 0x4D, 0x3D);
PNT_ID(kAsyncInfo, 0x00000036, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
class Access : public Object<IAccessOperation, IAsyncInfo> {
public:
    Access() : Object(L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Authorization.AppCapabilityAccess.AppCapabilityAccessStatus>") {}
    HRESULT STDMETHODCALLTYPE put_Completed(IAccessHandler* h) override {
        {
            Guard g(mu_);
            if (handler_) return static_cast<HRESULT>(0x80000018);  // E_ILLEGAL_DELEGATE_ASSIGNMENT
            handler_ = h;
        }
        if (h) h->Invoke(static_cast<IAccessOperation*>(this), Completed);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Completed(IAccessHandler** out) override {
        Guard g(mu_);
        return handler_.copy(out);
    }
    HRESULT STDMETHODCALLTYPE GetResults(INT32* out) override { return *out = 4 /*Allowed*/, S_OK; }
    HRESULT STDMETHODCALLTYPE get_Id(unsigned* out) override { return *out = 1, S_OK; }
    HRESULT STDMETHODCALLTYPE get_Status(AsyncStatus* out) override { return *out = Completed, S_OK; }
    HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* out) override { return *out = S_OK, S_OK; }
    HRESULT STDMETHODCALLTYPE Cancel() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kAccessOperation)) return static_cast<IAccessOperation*>(this);
        return IsEqualIID(id, kAsyncInfo) ? static_cast<IAsyncInfo*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kAccessOperation}; }

private:
    Lock mu_;
    Ref<IAccessHandler> handler_;
};
struct IGraphicsCaptureAccessStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(INT32 kind, IAccessOperation** out) = 0;
};
PNT_ID(kAccessStatics, 0x743ED370, 0x06EC, 0x5040, 0xA5, 0x8A, 0x90, 0x1F, 0x0F, 0x75, 0x70, 0x95);

// ---- the classes --------------------------------------------------------------------------

class SessionFactory : public Object<IActivationFactory, IGraphicsCaptureSessionStatics> {
public:
    SessionFactory() : Object(kSessionClass) {}
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE IsSupported(boolean* out) override { return out ? *out = true, S_OK : E_POINTER; }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kActivationFactory)) return static_cast<IActivationFactory*>(this);
        return IsEqualIID(id, kSessionStatics) ? static_cast<IGraphicsCaptureSessionStatics*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kActivationFactory, &kSessionStatics}; }
};

class ItemFactory : public Object<IActivationFactory, IGraphicsCaptureItemStatics, IGraphicsCaptureItemStatics2, IGraphicsCaptureItemInterop> {
public:
    ItemFactory() : Object(kItemClass) {}
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateForWindow(HWND window, REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!IsWindow(window) || window == GetDesktopWindow() || GetAncestor(window, GA_ROOT) != window) return E_INVALIDARG;
        return own(new Item(window, nullptr))->QueryInterface(id, out);
    }
    HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR monitor, REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        MONITORINFO m{};
        m.cbSize = sizeof m;
        if (!GetMonitorInfoW(monitor, &m)) return E_INVALIDARG;
        return own(new Item(nullptr, monitor))->QueryInterface(id, out);
    }
    HRESULT STDMETHODCALLTYPE CreateFromVisual(IInspectable*, IGraphicsCaptureItem** out) override { return out ? *out = nullptr, E_NOTIMPL : E_POINTER; }
    HRESULT STDMETHODCALLTYPE TryCreateFromWindowId(UINT64 window, IGraphicsCaptureItem** out) override {
        return out ? CreateForWindow(reinterpret_cast<HWND>(UINT_PTR(window)), kItem, reinterpret_cast<void**>(out)), S_OK : E_POINTER;
    }
    HRESULT STDMETHODCALLTYPE TryCreateFromDisplayId(UINT64 monitor, IGraphicsCaptureItem** out) override {
        return out ? CreateForMonitor(reinterpret_cast<HMONITOR>(UINT_PTR(monitor)), kItem, reinterpret_cast<void**>(out)), S_OK : E_POINTER;
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kActivationFactory)) return static_cast<IActivationFactory*>(this);
        if (IsEqualIID(id, kItemStatics)) return static_cast<IGraphicsCaptureItemStatics*>(this);
        if (IsEqualIID(id, kItemStatics2)) return static_cast<IGraphicsCaptureItemStatics2*>(this);
        return IsEqualIID(id, kItemInterop) ? static_cast<IGraphicsCaptureItemInterop*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kActivationFactory, &kItemStatics, &kItemStatics2}; }
};

class PoolFactory : public Object<IActivationFactory, IDirect3D11CaptureFramePoolStatics, IDirect3D11CaptureFramePoolStatics2> {
public:
    PoolFactory() : Object(kPoolClass) {}
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Create(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size, IDirect3D11CaptureFramePool** out) override {
        return make(device, format, buffers, size, false, out);
    }
    HRESULT STDMETHODCALLTYPE CreateFreeThreaded(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size, IDirect3D11CaptureFramePool** out) override {
        return make(device, format, buffers, size, true, out);
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kActivationFactory)) return static_cast<IActivationFactory*>(this);
        if (IsEqualIID(id, kFramePoolStatics)) return static_cast<IDirect3D11CaptureFramePoolStatics*>(this);
        return IsEqualIID(id, kFramePoolStatics2) ? static_cast<IDirect3D11CaptureFramePoolStatics2*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kActivationFactory, &kFramePoolStatics, &kFramePoolStatics2}; }

private:
    static HRESULT make(IInspectable* device, INT32 format, INT32 buffers, SizeInt32 size, bool own_thread, IDirect3D11CaptureFramePool** out) {
        if (!out) return E_POINTER;
        *out = nullptr;
        Ref<Pool> p = own(new Pool);
        if (HRESULT hr = p->start(device, format, buffers, size, own_thread); FAILED(hr)) return hr;
        p->AddRef();
        return *out = p.get(), S_OK;
    }
};

class AccessFactory : public Object<IActivationFactory, IGraphicsCaptureAccessStatics> {
public:
    AccessFactory() : Object(kAccessClass) {}
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RequestAccessAsync(INT32, IAccessOperation** out) override {
        return !out ? E_POINTER : (*out = new (std::nothrow) Access) ? S_OK : E_OUTOFMEMORY;
    }

protected:
    void* find(REFIID id) override {
        if (IsEqualIID(id, kActivationFactory)) return static_cast<IActivationFactory*>(this);
        return IsEqualIID(id, kAccessStatics) ? static_cast<IGraphicsCaptureAccessStatics*>(this) : nullptr;
    }
    std::vector<const IID*> ids() override { return {&kActivationFactory, &kAccessStatics}; }
};

}  // namespace

extern "C" HRESULT WINAPI PntGetActivationFactory(HSTRING name, IActivationFactory** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    const wchar_t* n = WindowsGetStringRawBuffer(name, nullptr);
    if (!lstrcmpW(n, kSessionClass)) *out = new (std::nothrow) SessionFactory;
    else if (!lstrcmpW(n, kItemClass)) *out = new (std::nothrow) ItemFactory;
    else if (!lstrcmpW(n, kPoolClass)) *out = new (std::nothrow) PoolFactory;
    else if (!lstrcmpW(n, kAccessClass)) *out = new (std::nothrow) AccessFactory;
    else return CLASS_E_CLASSNOTAVAILABLE;
    return *out ? S_OK : E_OUTOFMEMORY;
}
extern "C" HRESULT WINAPI PntCanUnloadNow() { return S_FALSE; }
