#include <windows.h>
#include <objbase.h>
#include <string>
#include "asio_driver.h"

static HMODULE g_hModule = nullptr;
static std::atomic<long> g_dllRefCount{0};

class AsioClassFactory : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++m_refCount;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = --m_refCount;
        if (c == 0) delete this;
        return c;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        auto* driver = new AsioMixerDriver();
        HRESULT hr = driver->QueryInterface(riid, ppv);
        driver->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) ++g_dllRefCount;
        else --g_dllRefCount;
        return S_OK;
    }

private:
    std::atomic<ULONG> m_refCount{1};
};

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (rclsid != CLSID_AsioMixer6Ch) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new AsioClassFactory();
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_dllRefCount == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer() {
    wchar_t modulePath[MAX_PATH] = {0};
    if (!GetModuleFileNameW(g_hModule, modulePath, MAX_PATH)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    const wchar_t* clsidStr = L"{6E7B9C10-4A2D-4F1E-9B8A-1234567890AB}";
    const wchar_t* driverName = L"Patchb@y";

    // Register COM CLSID
    std::wstring clsidKey = std::wstring(L"CLSID\\") + clsidStr;
    HKEY hKey = nullptr;
    LONG err = RegCreateKeyExW(HKEY_CLASSES_ROOT, clsidKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr);
    if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);

    err = RegSetValueExW(hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(driverName), (DWORD)((wcslen(driverName) + 1) * sizeof(wchar_t)));
    if (err == ERROR_SUCCESS) {
        HKEY hInproc = nullptr;
        err = RegCreateKeyExW(hKey, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr, &hInproc, nullptr);
        if (err == ERROR_SUCCESS) {
            err = RegSetValueExW(hInproc, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(modulePath), (DWORD)((wcslen(modulePath) + 1) * sizeof(wchar_t)));
            if (err == ERROR_SUCCESS) {
                const wchar_t* threading = L"Apartment";
                err = RegSetValueExW(hInproc, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(threading), (DWORD)((wcslen(threading) + 1) * sizeof(wchar_t)));
            }
            RegCloseKey(hInproc);
        }
    }
    RegCloseKey(hKey);
    if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);

    // Register in HKLM\SOFTWARE\ASIO\Patchb@y
    std::wstring asioKey = std::wstring(L"SOFTWARE\\ASIO\\") + driverName;
    err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, asioKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr);
    if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);

    err = RegSetValueExW(hKey, L"CLSID", 0, REG_SZ, reinterpret_cast<const BYTE*>(clsidStr), (DWORD)((wcslen(clsidStr) + 1) * sizeof(wchar_t)));
    if (err == ERROR_SUCCESS) {
        err = RegSetValueExW(hKey, L"Description", 0, REG_SZ, reinterpret_cast<const BYTE*>(driverName), (DWORD)((wcslen(driverName) + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(hKey);
    if (err != ERROR_SUCCESS) return HRESULT_FROM_WIN32(err);

    // Migration: drop the pre-1.4.2 driver name so hosts list only Patchb@y
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\ASIO Mixer 6Ch (WASAPI)");

    return S_OK;
}

STDAPI DllUnregisterServer() {
    RegDeleteTreeW(HKEY_CLASSES_ROOT, L"CLSID\\{6E7B9C10-4A2D-4F1E-9B8A-1234567890AB}");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\Patchb@y");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\ASIO Mixer 6Ch (WASAPI)");
    return S_OK;
}
