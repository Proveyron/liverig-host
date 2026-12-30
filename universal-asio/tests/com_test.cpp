#include <windows.h>
#include <unknwn.h>

#include <asio/iasiodrv.h>

#include <cstdio>

namespace
{
const CLSID kClsid = {0xB7E3F4A1, 0x6C2D, 0x4E8F, {0x9A, 0x1B, 0x2C, 0x3D, 0x4E, 0x5F, 0x60, 0x71}};
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2)
    {
        wprintf(L"usage: AsioComTest <UniversalAsio64.dll>\n");
        return 2;
    }

    CoInitialize(nullptr);
    HMODULE module = LoadLibraryW(argv[1]);
    if (!module)
    {
        wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
        return 3;
    }

    auto getClass = (LPFNGETCLASSOBJECT)GetProcAddress(module, "DllGetClassObject");
    if (!getClass)
    {
        wprintf(L"DllGetClassObject export missing\n");
        return 4;
    }

    IClassFactory* factory = nullptr;
    HRESULT hr = getClass(kClsid, IID_IClassFactory, (void**)&factory);
    if (FAILED(hr) || !factory)
    {
        wprintf(L"DllGetClassObject failed: 0x%08X\n", (unsigned)hr);
        return 5;
    }

    IUnknown* unknown = nullptr;
    hr = factory->CreateInstance(nullptr, IID_IUnknown, (void**)&unknown);
    factory->Release();
    if (FAILED(hr) || !unknown)
    {
        wprintf(L"CreateInstance failed: 0x%08X\n", (unsigned)hr);
        return 6;
    }

    auto* asio = static_cast<IASIO*>(unknown);
    char name[64]{};
    asio->getDriverName(name);
    long inputs = 0, outputs = 0;
    asio->getChannels(&inputs, &outputs);
    long minSize = 0, maxSize = 0, preferred = 0, granularity = 0;
    asio->getBufferSize(&minSize, &maxSize, &preferred, &granularity);
    const ASIOBool opened = asio->init(nullptr);
    char error[256]{};
    asio->getErrorMessage(error);

    std::printf("driver: %s\nchannels: %ld in / %ld out\nbuffer: %ld..%ld pref %ld\n"
                "init: %s\nmessage: %s\n",
                name, inputs, outputs, minSize, maxSize, preferred,
                opened ? "true" : "false", error);

    asio->Release();
    FreeLibrary(module);
    CoUninitialize();
    return 0;
}

