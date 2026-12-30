// pntui.dll: the InteractionTracker of Windows.UI.Composition, with which programs scroll and zoom (Word's pages, Excel's cells).
//
// Where a tracker is, Windows' compositor tells the program that owns it. The window manager is that, and it is not here: the kernel draws
// what programs compose (kernel/src/win32k/dcomp.cpp). So each tracker of Windows' gets a cover, which passes on all that is asked of it, and
// tells the owner of a change once that is on the screen. It moves by what the program asks for, not by a finger.
//
// The interfaces are those of Windows.UI.winmd, and what they do is in the documentation of Windows.UI.Composition.Interactions.
#include <windows.h>

#include <activation.h>
#include <inspectable.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>
#include <utility>
#include <vector>

namespace {

struct Vector3 {
    float x, y, z;
};
struct IInteractionTrackerValuesChangedArgs : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Position(Vector3* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RequestId(INT32* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Scale(float* out) = 0;
};
struct IInteractionTrackerStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(IUnknown* compositor, IUnknown** out) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateWithOwner(IUnknown* compositor, IUnknown* owner, IUnknown** out) = 0;
};
struct IInteractionTrackerStatics2 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE SetBindingMode(IUnknown* one, IUnknown* other, UINT32 axes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBindingMode(IUnknown* one, IUnknown* other, UINT32* axes) = 0;
};
struct IAsyncActionCompletedHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IUnknown* action, int status) = 0;
};
constexpr GUID kCompleted = {0xA4ED5C81, 0x76C9, 0x40BD, {0x8B, 0xE6, 0xB1, 0xD9, 0x0F, 0xB2, 0x0A, 0xE7}};
constexpr GUID kCompositor5 = {0x48EA31AD, 0x7FCD, 0x4076, {0xA7, 0x9C, 0x90, 0xCC, 0x4B, 0x85, 0x2C, 0x9B}};
constexpr GUID kTracker = {0x2A8E8CB1, 0x1000, 0x4416, {0x83, 0x63, 0xCC, 0x27, 0xFB, 0x87, 0x73, 0x08}};
constexpr GUID kTracker4 = {0xEBD222BC, 0x04AF, 0x4AC7, {0x84, 0x7D, 0x06, 0xEA, 0x36, 0xE8, 0x0A, 0x16}};
constexpr GUID kTracker5 = {0xD3EF5DA2, 0xA254, 0x40E4, {0x88, 0xD5, 0x44, 0xE4, 0xE1, 0x6B, 0x58, 0x09}};
constexpr GUID kStatics = {0xBBA5D7B7, 0x6590, 0x4498, {0x8D, 0x6C, 0xEB, 0x62, 0xB5, 0x14, 0xC9, 0x2A}};
constexpr GUID kStatics2 = {0x35E53720, 0x46B7, 0x5CB0, {0xB5, 0x05, 0xF3, 0xD6, 0x88, 0x4A, 0x61, 0x63}};
constexpr GUID kChangedArgs = {0xCF1578EF, 0xD3DF, 0x4501, {0xB9, 0xE6, 0xF0, 0x2F, 0xB2, 0x2F, 0x73, 0xD0}};

// Methods by their places in the tables of their interfaces, those of IInspectable first.
constexpr int kRequestCommitAsync = 25;  // ICompositor5
constexpr int kPutCompleted = 6;         // IAsyncAction
constexpr int kValuesChanged = 11;       // IInteractionTrackerOwner
enum { kMaxPosition = 8, kMaxScale = 10, kMinPosition = 12, kMinScale = 14, kPosition = 19, kScale = 23, kTo = 32, kBy = 33, kToScale = 36, kMethods = 39 };
enum { kTo4 = 6, kBy4 = 7, kMethods4 = 9 };  // IInteractionTracker4: the same with an option, 1 for "beyond the limits as well"
enum { kTo5 = 6, kMethods5 = 7 };            // IInteractionTracker5: with one more

template <typename... A>
HRESULT call(IUnknown* object, int method, A... a) {
    return (*reinterpret_cast<HRESULT(STDMETHODCALLTYPE***)(void*, A...)>(object))[method](object, a...);
}

struct Cover;
struct Face {  // an interface of the cover's, and the same one of Windows' tracker
    void* const* table;
    IUnknown* inner;
    Cover* of;
};
// Every other method goes on to Windows' tracker as it is.
template <int method>
[[gnu::naked]] void forward() {
#if defined(__aarch64__)
    asm("ldr x0, [x0, #8]\n ldr x16, [x0]\n ldr x16, [x16, #%c0]\n br x16" ::"i"(method * 8));
#elif defined(__x86_64__)
    asm("movq 8(%%rcx), %%rcx\n movq (%%rcx), %%rax\n jmpq *%c0(%%rax)" ::"i"(method * 8));
#else
    asm("movl 4(%%esp), %%eax\n movl 4(%%eax), %%eax\n movl %%eax, 4(%%esp)\n movl (%%eax), %%eax\n jmpl *%c0(%%eax)" ::"i"(method * 4));
#endif
}

struct Values {
    Vector3 at{};
    float scale = 1;
    bool operator==(const Values& v) const { return at.x == v.at.x && at.y == v.at.y && scale == v.scale; }
};
struct Cover {
    Face tracker, fourth, fifth;
    IUnknown *owner, *compositor;
    std::atomic<LONG> refs{1};
    Values asked, told;  // where the program wants it, and where it is, as far as the program knows

    Vector3 limited(Vector3 p) const {
        Vector3 least{}, most{};
        call(tracker.inner, kMinPosition, &least), call(tracker.inner, kMaxPosition, &most);
        return {std::max(least.x, std::min(p.x, most.x)), std::max(least.y, std::min(p.y, most.y)), 0};
    }
    void go(const Values& to, int request, bool free);
};
struct Binding {  // these two move together, along these axes: 1 X, 2 Y, 4 the scale
    Cover *one, *other;
    UINT32 axes;
    bool is(const Cover* a, const Cover* b) const { return (one == a && other == b) || (one == b && other == a); }
};
std::vector<Binding> g_bindings;
struct Lock {  // guards them: threads have compositors of their own
    static inline SRWLOCK lock = SRWLOCK_INIT;
    Lock() { AcquireSRWLockExclusive(&lock); }
    ~Lock() { ReleaseSRWLockExclusive(&lock); }
};

ULONG STDMETHODCALLTYPE add_ref(Face* f) { return ULONG(++f->of->refs); }
ULONG STDMETHODCALLTYPE release(Face* f) {
    Cover* c = f->of;
    if (const LONG left = --c->refs) return ULONG(left);
    {
        Lock l;
        std::erase_if(g_bindings, [&](const Binding& b) { return b.one == c || b.other == c; });
    }
    for (IUnknown* held : {c->tracker.inner, c->fourth.inner, c->fifth.inner, c->owner, c->compositor})
        if (held) held->Release();
    delete c;
    return 0;
}
HRESULT STDMETHODCALLTYPE query(Face* f, REFIID id, void** out) {
    Cover& c = *f->of;
    Face* face = id == kTracker || id == __uuidof(IUnknown) || id == __uuidof(IInspectable) ? &c.tracker : id == kTracker4 ? &c.fourth : id == kTracker5 ? &c.fifth : nullptr;
    // What else it is, an object of the compositor's, it is as Windows' own: that is what expressions refer to.
    if (!face || !face->inner) return c.tracker.inner->QueryInterface(id, out);
    return *out = face, add_ref(f), S_OK;
}

// A change on its way to the owner: it is told when the commit is done that the change went with.
struct News final : IAsyncActionCompletedHandler, IInteractionTrackerValuesChangedArgs {
    News(Cover* c, const Values& v, int r) : of(c), values(v), request(r) { add_ref(&c->tracker); }
    Cover* of;
    Values values;
    int request;
    std::atomic<LONG> refs{1};

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == kChangedArgs || id == __uuidof(IInspectable)) *out = static_cast<IInteractionTrackerValuesChangedArgs*>(this);
        else if (id == kCompleted || id == __uuidof(IUnknown) || id == __uuidof(IAgileObject)) *out = static_cast<IAsyncActionCompletedHandler*>(this);
        else return *out = nullptr, E_NOINTERFACE;
        return AddRef(), S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(++refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = --refs;
        if (!left) release(&of->tracker), delete this;
        return ULONG(left);
    }
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* n, IID** ids) override { return *n = 0, *ids = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* name) override { return *name = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* t) override { return *t = BaseTrust, S_OK; }
    HRESULT STDMETHODCALLTYPE get_Position(Vector3* out) override { return *out = values.at, S_OK; }
    HRESULT STDMETHODCALLTYPE get_RequestId(INT32* out) override { return *out = request, S_OK; }
    HRESULT STDMETHODCALLTYPE get_Scale(float* out) override { return *out = values.scale, S_OK; }
    HRESULT STDMETHODCALLTYPE Invoke(IUnknown*, int) override {
        of->told = values;
        return call(of->owner, kValuesChanged, reinterpret_cast<IUnknown*>(&of->tracker), static_cast<IInteractionTrackerValuesChangedArgs*>(this));
    }
};

// It goes there, and those that are bound to it come along, within their limits or free of them as it is.
void Cover::go(const Values& to, int request, bool free) {
    if (to == asked || std::isnan(to.at.x + to.at.y + to.scale)) return;  // only changes are told
    asked = to;
    if (!owner) told = to;
    else if (auto* news = new (std::nothrow) News(this, to, request)) {
        IUnknown* action = nullptr;
        if (compositor && call(compositor, kRequestCommitAsync, &action) >= 0 && action)
            call(action, kPutCompleted, static_cast<IAsyncActionCompletedHandler*>(news)), action->Release();
        news->Release();
    }
    for (size_t i = 0;; ++i) {
        Binding b;
        {
            Lock l;
            if (i >= g_bindings.size()) break;
            b = g_bindings[i];
        }
        if (b.one != this && b.other != this) continue;
        Cover& c = b.one == this ? *b.other : *b.one;
        Values v = c.asked;
        if (b.axes & 1) v.at.x = to.at.x;
        if (b.axes & 2) v.at.y = to.at.y;
        if (b.axes & 4) v.scale = to.scale;
        if (!free) v.at = c.limited(v.at);
        c.go(v, 0, free);
    }
}

HRESULT moved(HRESULT hr, Cover& c, Vector3 p, bool free, int request) {
    if (hr >= 0) c.go({free ? p : c.limited(p), c.asked.scale}, request, free);
    return hr;
}
Vector3 beyond(const Face* f, Vector3 by) { return {f->of->asked.at.x + by.x, f->of->asked.at.y + by.y, 0}; }

HRESULT STDMETHODCALLTYPE get_position(Face* f, Vector3* out) { return *out = f->of->told.at, S_OK; }
HRESULT STDMETHODCALLTYPE get_scale(Face* f, float* out) { return *out = f->of->told.scale, S_OK; }
HRESULT STDMETHODCALLTYPE to(Face* f, Vector3 p, INT32* id) { return moved(call(f->inner, kTo, p, id), *f->of, p, false, *id); }
HRESULT STDMETHODCALLTYPE by(Face* f, Vector3 p, INT32* id) { return moved(call(f->inner, kBy, p, id), *f->of, beyond(f, p), false, *id); }
HRESULT STDMETHODCALLTYPE to4(Face* f, Vector3 p, int free, INT32* id) { return moved(call(f->inner, kTo4, p, free, id), *f->of, p, free, *id); }
HRESULT STDMETHODCALLTYPE by4(Face* f, Vector3 p, int free, INT32* id) { return moved(call(f->inner, kBy4, p, free, id), *f->of, beyond(f, p), free, *id); }
HRESULT STDMETHODCALLTYPE to5(Face* f, Vector3 p, int free, int update, INT32* id) {
    return moved(call(f->inner, kTo5, p, free, update, id), *f->of, p, free, *id);
}
HRESULT STDMETHODCALLTYPE to_scale(Face* f, float scale, Vector3 centre, INT32* id) {  // what is at the centre stays there
    const HRESULT hr = call(f->inner, kToScale, scale, centre, id);
    if (hr < 0) return hr;
    Cover& c = *f->of;
    float least = 1, most = 1;
    call(f->inner, kMinScale, &least), call(f->inner, kMaxScale, &most);
    scale = std::max(least, std::min(scale, most));
    const float k = scale / c.asked.scale;
    c.go({c.limited({(c.asked.at.x + centre.x) * k - centre.x, (c.asked.at.y + centre.y) * k - centre.y, 0}), scale}, *id, false);
    return hr;
}

const struct Tables {
    void *tracker[kMethods], *fourth[kMethods4], *fifth[kMethods5];
    template <int... method>
    static void fill(void** table, std::integer_sequence<int, method...>) {
        ((table[method] = reinterpret_cast<void*>(&forward<method>)), ...);
        table[0] = (void*)query, table[1] = (void*)add_ref, table[2] = (void*)release;
    }
    Tables() {
        fill(tracker, std::make_integer_sequence<int, kMethods>());
        fill(fourth, std::make_integer_sequence<int, kMethods4>());
        fill(fifth, std::make_integer_sequence<int, kMethods5>());
        tracker[kPosition] = (void*)get_position, tracker[kScale] = (void*)get_scale;
        tracker[kTo] = (void*)to, tracker[kBy] = (void*)by, tracker[kToScale] = (void*)to_scale;
        fourth[kTo4] = (void*)to4, fourth[kBy4] = (void*)by4, fifth[kTo5] = (void*)to5;
    }
} g_tables;

Cover* cover_of(IUnknown* tracker) {
    auto* f = reinterpret_cast<Face*>(tracker);
    return f && f->table == g_tables.tracker ? f->of : nullptr;
}

struct Factory final : IActivationFactory, IInteractionTrackerStatics, IInteractionTrackerStatics2 {
    IUnknown* inner = nullptr;  // Windows'

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == kStatics) *out = static_cast<IInteractionTrackerStatics*>(this);
        else if (id == kStatics2) *out = static_cast<IInteractionTrackerStatics2*>(this);
        else if (id == __uuidof(IUnknown) || id == __uuidof(IInspectable) || id == __uuidof(IActivationFactory) || id == __uuidof(IAgileObject)) *out = static_cast<IActivationFactory*>(this);
        else return inner->QueryInterface(id, out);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }  // it is always there
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* n, IID** ids) override { return *n = 0, *ids = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* name) override { return *name = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* t) override { return *t = BaseTrust, S_OK; }
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable** out) override { return *out = nullptr, E_NOTIMPL; }

    template <typename... A>
    HRESULT windows(const GUID& statics, int method, A... a) {
        IUnknown* s;
        HRESULT hr = inner->QueryInterface(statics, reinterpret_cast<void**>(&s));
        if (hr >= 0) hr = call(s, method, a...), s->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Create(IUnknown* compositor, IUnknown** out) override { return CreateWithOwner(compositor, nullptr, out); }
    HRESULT STDMETHODCALLTYPE CreateWithOwner(IUnknown* compositor, IUnknown* owner, IUnknown** out) override {
        const HRESULT hr = owner ? windows(kStatics, 7, compositor, owner, out) : windows(kStatics, 6, compositor, out);
        if (hr < 0) return hr;
        auto* c = new (std::nothrow) Cover{{g_tables.tracker, *out}, {g_tables.fourth}, {g_tables.fifth}, owner};
        if (!c) return hr;
        c->tracker.of = c->fourth.of = c->fifth.of = c;
        c->tracker.inner->QueryInterface(kTracker4, reinterpret_cast<void**>(&c->fourth.inner));
        c->tracker.inner->QueryInterface(kTracker5, reinterpret_cast<void**>(&c->fifth.inner));
        if (owner) owner->AddRef(), compositor->QueryInterface(kCompositor5, reinterpret_cast<void**>(&c->compositor));
        *out = reinterpret_cast<IUnknown*>(&c->tracker);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetBindingMode(IUnknown* a, IUnknown* b, UINT32 axes) override {
        Cover *one = cover_of(a), *other = cover_of(b);
        const HRESULT hr = windows(kStatics2, 6, one ? one->tracker.inner : a, other ? other->tracker.inner : b, axes);
        if (hr < 0 || !one || !other) return hr;
        Lock l;
        std::erase_if(g_bindings, [&](const Binding& x) { return x.is(one, other); });
        if (axes) g_bindings.push_back({one, other, axes});
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetBindingMode(IUnknown* a, IUnknown* b, UINT32* axes) override {
        Cover *one = cover_of(a), *other = cover_of(b);
        return windows(kStatics2, 7, one ? one->tracker.inner : a, other ? other->tracker.inner : b, axes);
    }
} g_factory;

}  // namespace

extern "C" HRESULT WINAPI PntGetActivationFactory(HSTRING name, IActivationFactory** out) {
    *out = nullptr;
    if (!g_factory.inner) {
        const FARPROC get = GetProcAddress(LoadLibraryW(L"dcomp.dll"), "DllGetActivationFactory");
        if (!get) return HRESULT_FROM_WIN32(GetLastError());
        if (HRESULT hr = reinterpret_cast<HRESULT(WINAPI*)(HSTRING, IUnknown**)>(reinterpret_cast<void*>(get))(name, &g_factory.inner); hr < 0) return hr;
    }
    return *out = &g_factory, S_OK;
}
extern "C" HRESULT WINAPI PntCanUnloadNow() { return S_FALSE; }
