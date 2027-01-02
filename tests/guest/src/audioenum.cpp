// MMDeviceEnumerator exposes IMMDeviceEnumeratorPrivate (queried by dmusic.dll without checking HRESULT).
#include <windows.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <cstdint>
#include <cstdio>

static const CLSID kCLSID_MMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const IID kIID_IMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const IID kIID_IMMDeviceEnumeratorPrivate = {
    0x3E52272F, 0x3C89, 0x45F8, {0xBE, 0x26, 0xCB, 0x3B, 0x91, 0xAB, 0x42, 0xA0}};
static const GUID kDummyGuid = {
    0x11111111, 0x2222, 0x3333, {0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55}};

struct IMMDeviceEnumeratorPrivate : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE EnumDevnodes(const GUID*, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnumDeviceInterfaces(REFGUID, IMMDeviceCollection**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceInterfaceFromPnpId(LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterPnpHandleNotificationCallback(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterPnpHandleNotificationCallback(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDevnodeFromDeviceInstanceId(LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnumDeviceInterfaces2(REFGUID, DWORD, void**) = 0;
};

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) return 1;

    int rc = 0;
    IMMDeviceEnumerator* en = nullptr;
    hr = CoCreateInstance(kCLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, kIID_IMMDeviceEnumerator,
                          reinterpret_cast<void**>(&en));
    if (FAILED(hr) || !en) {
        CoUninitialize();
        return 2;
    }

    IMMDeviceEnumeratorPrivate* priv = nullptr;
    hr = en->QueryInterface(kIID_IMMDeviceEnumeratorPrivate, reinterpret_cast<void**>(&priv));
    if (FAILED(hr) || !priv) {
        en->Release();
        CoUninitialize();
        return 3;
    }

    IMMDeviceEnumerator* en2 = nullptr;
    if (FAILED(priv->QueryInterface(kIID_IMMDeviceEnumerator, reinterpret_cast<void**>(&en2))) || !en2) {
        rc = 4;
    } else {
        en2->Release();
    }

    if (!rc && priv->EnumDevnodes(nullptr, nullptr) != E_POINTER) rc = 5;
    if (!rc && priv->EnumDeviceInterfaces(GUID_NULL, nullptr) != E_POINTER) rc = 6;
    if (!rc && priv->GetDeviceInterfaceFromPnpId(nullptr, nullptr) != E_POINTER) rc = 7;
    if (!rc && priv->RegisterPnpHandleNotificationCallback(nullptr, nullptr) != E_POINTER) rc = 8;
    if (!rc && priv->UnregisterPnpHandleNotificationCallback(nullptr, nullptr) != E_POINTER) rc = 9;
    if (!rc && priv->GetDevnodeFromDeviceInstanceId(nullptr, nullptr) != E_POINTER) rc = 10;
    if (!rc && priv->EnumDeviceInterfaces2(GUID_NULL, 0, nullptr) != E_POINTER) rc = 11;

    void* dummy_out = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    if (!rc && (priv->GetDeviceInterfaceFromPnpId(nullptr, &dummy_out) != E_POINTER || dummy_out != nullptr)) rc = 15;
    dummy_out = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
    if (!rc && (priv->GetDevnodeFromDeviceInstanceId(nullptr, &dummy_out) != E_POINTER || dummy_out != nullptr)) rc = 16;

    IMMDeviceCollection* col = reinterpret_cast<IMMDeviceCollection*>(static_cast<uintptr_t>(0x1));
    hr = priv->EnumDeviceInterfaces(GUID_NULL, &col);
    if (!rc && (hr != E_INVALIDARG || col != nullptr)) rc = 12;

    col = nullptr;
    hr = priv->EnumDeviceInterfaces(kDummyGuid, &col);
    if (!rc && (hr != S_OK || !col)) rc = 13;
    if (col) {
        UINT count = 999;
        if (!rc && (col->GetCount(&count) != S_OK || count != 0)) rc = 14;
        col->Release();
    }

    priv->Release();
    en->Release();
    CoUninitialize();
    if (rc) return rc;

    std::puts("IMMDeviceEnumeratorPrivate: QI, null-checks, and EnumDeviceInterfaces ok");
    return 0;
}
