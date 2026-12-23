#include "DeviceManager.h"

#include "Utils.h"

DeviceManager::DeviceManager() {
    ComPtr<IDXGIFactory1> f;
    CheckHRESULT(CreateDXGIFactory1(IID_PPV_ARGS(&f)), "CreateDXGIFactory1");

    ComPtr<IDXGIAdapter1> a;
    CheckHRESULT(f->EnumAdapters1(0, &a), "EA1");

    ComPtr<IDXGIOutput> o;
    CheckHRESULT(a->EnumOutputs(0, &o), "EO");
    CheckHRESULT(o->QueryInterface(IID_PPV_ARGS(&output1_)), "QI1");

    D3D_FEATURE_LEVEL fl;
    CheckHRESULT(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device_, &fl, &context_), "DCD");
}
