// Exercise the installed OptiScaler proxy, without creating a visible window or
// supplying game inputs. This test covers chain creation, not active generation.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
using Microsoft::WRL::ComPtr;
#define TRY(op) do { HRESULT hr=(op); if (FAILED(hr)) { std::fprintf(stderr,"%s: %08x\n",#op,unsigned(hr)); return 1; } } while(0)

int main() {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND hwnd=CreateWindowExW(0,L"STATIC",L"FSR Fields P5",WS_POPUP,0,0,3840,2160,
                              nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!hwnd) return 1;
    {
        ComPtr<IDXGIFactory4> factory;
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
        TRY(chain->Present(0,DXGI_PRESENT_TEST));
        TRY(device->GetDeviceRemovedReason());
    }
    DestroyWindow(hwnd);
    std::puts("P5 chain OK");
}
