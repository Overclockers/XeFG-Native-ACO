// Exercise the installed OptiScaler proxy, without creating a visible window or
// supplying game inputs. This test covers chain creation, not active generation.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#ifdef P6_STREAMLINE
#include <sl.h>
#include <filesystem>
#endif
using Microsoft::WRL::ComPtr;
#define TRY(op) do { HRESULT hr=(op); if (FAILED(hr)) { std::fprintf(stderr,"%s: %08x\n",#op,unsigned(hr)); return 1; } } while(0)

int main() {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#ifdef P6_STREAMLINE
    auto dir=std::filesystem::absolute(L"Streamline");
    auto slModule=LoadLibraryW((dir/L"sl.interposer.dll").c_str());
    if (!slModule) return 10;
    auto init=reinterpret_cast<PFun_slInit*>(GetProcAddress(slModule,"slInit"));
    auto setDevice=reinterpret_cast<PFun_slSetD3DDevice*>(GetProcAddress(slModule,"slSetD3DDevice"));
    auto stop=reinterpret_cast<PFun_slShutdown*>(GetProcAddress(slModule,"slShutdown"));
    auto createFactory=reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(slModule,"CreateDXGIFactory1"));
    if (!init || !setDevice || !stop || !createFactory) return 11;
    const wchar_t* pluginPath=dir.c_str();
    sl::Feature features[]={sl::kFeaturePCL};
    sl::Preferences pref{};
    pref.pathsToPlugins=&pluginPath;
    pref.numPathsToPlugins=1;
    pref.featuresToLoad=features;
    pref.numFeaturesToLoad=1;
    pref.flags=sl::PreferenceFlags::eDisableCLStateTracking;
    pref.renderAPI=sl::RenderAPI::eD3D12;
    pref.projectId="5d7873f3-672c-4d3d-a211-ef2c39169604";
    pref.engineVersion="1.0";
    const auto started=init(pref,sl::kSDKVersion);
    std::fprintf(stderr,"slInit %d\n",int(started));
    if (started!=sl::Result::eOk) return 12;
#endif
    HWND hwnd=CreateWindowExW(0,L"STATIC",L"FSR Fields P5",WS_POPUP,0,0,3840,2160,
                              nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!hwnd) return 1;
    {
        ComPtr<IDXGIFactory4> factory;
#ifdef P6_STREAMLINE
        // Keep the import of dxgi.dll and allow a non-interposed control.
        if (!GetEnvironmentVariableW(L"P6_DIRECT_FACTORY",nullptr,0))
            TRY(createFactory(IID_PPV_ARGS(&factory)));
        else
#endif
        TRY(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i=0;;++i) {
            TRY(factory->EnumAdapters1(i,&adapter));
            DXGI_ADAPTER_DESC1 a{};
            TRY(adapter->GetDesc1(&a));
            if (a.VendorId==0x1002 && a.DeviceId==0x7550) break;
            adapter.Reset();
        }
        ComPtr<ID3D12Device> device;
        TRY(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device)));
#ifdef P6_STREAMLINE
        const auto deviceResult=setDevice(device.Get());
        std::fprintf(stderr,"slSetD3DDevice %d\n",int(deviceResult));
        if (deviceResult!=sl::Result::eOk) return 13;
#endif
        D3D12_COMMAND_QUEUE_DESC q{};
        ComPtr<ID3D12CommandQueue> queue;
        TRY(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width=3840;
        d.Height=2160;
        d.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
        d.SampleDesc.Count=1;
        d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount=3;
        d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.Flags=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        ComPtr<IDXGISwapChain1> chain;
        TRY(factory->CreateSwapChainForHwnd(queue.Get(),hwnd,&d,nullptr,nullptr,&chain));
        DXGI_SWAP_CHAIN_DESC1 actual{};
        TRY(chain->GetDesc1(&actual));
        if (actual.Width!=d.Width || actual.Height!=d.Height || actual.Format!=d.Format || actual.BufferCount!=3)
            return 2;
        for (UINT i=0;i<actual.BufferCount;++i) {
            ComPtr<ID3D12Resource> buffer;
            TRY(chain->GetBuffer(i,IID_PPV_ARGS(&buffer)));
            if (!buffer || buffer->GetDesc().Format!=d.Format) return 3;
        }
#ifdef P6_STREAMLINE
        std::fprintf(stderr,"game swapchain %p\n",chain.Get());
        const bool testFirst=GetEnvironmentVariableW(L"P6_TEST_FIRST",nullptr,0)!=0;
        if (testFirst) TRY(chain->Present(0,DXGI_PRESENT_TEST));
        for (int i=0;i<40;++i) {
            if (i==20) {
                DXGI_PRESENT_PARAMETERS params{};
                TRY(chain->Present1(0,DXGI_PRESENT_TEST,&params));
                TRY(chain->ResizeBuffers(3,d.Width,d.Height,d.Format,d.Flags));
            }
            TRY(chain->Present(0,DXGI_PRESENT_ALLOW_TEARING));
            Sleep(10);
        }
        Sleep(200);
        std::fprintf(stderr,"40 presents, resize, Present1 test OK\n");
#else
        TRY(chain->Present(0,DXGI_PRESENT_TEST));
#endif
        TRY(device->GetDeviceRemovedReason());
    }
    DestroyWindow(hwnd);
#ifdef P6_STREAMLINE
    if (stop()!=sl::Result::eOk) return 14;
#endif
    std::puts("P5 chain OK");
}
