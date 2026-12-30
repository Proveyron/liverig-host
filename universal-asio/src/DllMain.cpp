#include "AsioDriver.h"
#include "Config.h"

#include <windows.h>
#include <unknwn.h>

#include <atomic>
#include <iterator>
#include <new>
#include <string>

namespace
{
HINSTANCE g_module = nullptr;
const CLSID kDriverClsid = {0xB7E3F4A1, 0x6C2D, 0x4E8F, {0x9A, 0x1B, 0x2C, 0x3D, 0x4E, 0x5F, 0x60, 0x71}};
constexpr wchar_t kAsioName[] = L"Universal Console ASIO";
constexpr wchar_t kClsidText[] = L"{B7E3F4A1-6C2D-4E8F-9A1B-2C3D4E5F6071}";

std::wstring ModulePath()
{
    wchar_t path[MAX_PATH * 4]{};
    const DWORD length = GetModuleFileNameW(g_module, path, (DWORD)std::size(path));
    return std::wstring(path, length);
}

HRESULT SetString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, const std::wstring& value)
{
    HKEY key = nullptr;
    LSTATUS status = RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    status = RegSetValueExW(key, valueName, 0, REG_SZ, (const BYTE*)value.c_str(),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(status);
}

void LockModule();
void UnlockModule();

class AsioClassFactory final : public IClassFactory
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)++refs_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const long value = --refs_;
        if (value == 0) delete this;
        return (ULONG)value;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (outer) return CLASS_E_NOAGGREGATION;
        return CreateAsioDriver(riid, ppv);
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override
    {
        if (lock) LockModule(); else UnlockModule();
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
};

void LockModule() {}
void UnlockModule() {}
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv)
{
    if (!IsEqualCLSID(clsid, kDriverClsid)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) AsioClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(riid, ppv);
    factory->Release();
    return result;
}

STDAPI DllCanUnloadNow()
{
    return S_FALSE;
}

STDAPI DllRegisterServer()
{
    const std::wstring dll = ModulePath();
    const std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidText;
    const std::wstring inprocKey = clsidKey + L"\\InprocServer32";

    HRESULT result = SetString(HKEY_LOCAL_MACHINE, clsidKey.c_str(), nullptr, kAsioName);
    if (FAILED(result)) return result;
    result = SetString(HKEY_LOCAL_MACHINE, inprocKey.c_str(), nullptr, dll);
    if (FAILED(result)) return result;
    result = SetString(HKEY_LOCAL_MACHINE, inprocKey.c_str(), L"ThreadingModel", L"Both");
    if (FAILED(result)) return result;

    const std::wstring asioKey = std::wstring(L"SOFTWARE\\ASIO\\") + kAsioName;
    result = SetString(HKEY_LOCAL_MACHINE, asioKey.c_str(), L"CLSID", kClsidText);
    if (FAILED(result)) return result;
    result = SetString(HKEY_LOCAL_MACHINE, asioKey.c_str(), L"Description", kAsioName);
    if (FAILED(result)) return result;
    result = SetString(HKEY_LOCAL_MACHINE, asioKey.c_str(), L"Message", L"");
    if (FAILED(result)) return result;

    LogLine(L"Registered " + dll);
    return S_OK;
}

STDAPI DllUnregisterServer()
{
    const std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidText;
    const std::wstring asioKey = std::wstring(L"SOFTWARE\\ASIO\\") + kAsioName;
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidKey.c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, asioKey.c_str());
    LogLine(L"Unregistered");
    return S_OK;
}
