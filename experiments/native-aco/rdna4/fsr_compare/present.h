#pragma once
#ifdef FIELDS_METER
#include "meter.h"
#endif
// Standalone replay only. The NGX provider never sleeps or owns a swap chain.
struct FieldsPresenter {
    ComPtr<IDXGISwapChain3> chain;
    HWND window=nullptr;
    HANDLE timer=nullptr, latency=nullptr;
    LONGLONG hz=0, epoch=0;
    UINT fps=0, flags=0;
    UINT64 index=0;
#ifdef FIELDS_METER
    ReplayMeter meter;
    unsigned warmup=0;
    bool fullscreen=false;
    void startCapture() {
        if (!meter.length) return;
        if (flag("LAB_P4_GATE")) {
            std::ofstream("ready.tmp")<<GetCurrentProcessId()<<" "<<fps;
            std::filesystem::rename("ready.tmp","ready.flag");
            const auto timeout=now()+10*hz;
            while (!std::filesystem::exists("start.flag")) {
                if (now()>timeout) throw std::runtime_error("capture gate timeout");
                Sleep(10);
            }
        }
        if (fullscreen) ShowWindow(window,SW_SHOW);
    }
#endif

    ~FieldsPresenter() {
#ifdef FIELDS_METER
        meter.disable();
        meter.api.Reset();
#endif
        if (latency) CloseHandle(latency);
        if (timer) CloseHandle(timer);
        chain.Reset();
        if (window) DestroyWindow(window);
    }

    static LONGLONG now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }

    void init(Queue& gpu, bool visible, unsigned mult, unsigned samples, unsigned skip) {
        fps=settingU("LAB_PRESENT_FPS",0);
#ifndef FIELDS_METER
        if (flag("LAB_P4_PLAN")) throw std::runtime_error("rebuild with --flip-meter");
#endif
#ifdef FIELDS_METER
        warmup=skip;
        fullscreen=flag("LAB_P4_PLAN") && visible;
        if (flag("LAB_P4_PLAN") && !visible && !flag("LAB_P4_HIDDEN"))
            throw std::runtime_error("P4 requires an HWND");
        if (fullscreen || flag("LAB_P4_HIDDEN")) {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            DEVMODEW dm{};
            dm.dmSize=sizeof(dm);
            if (!EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&dm) || dm.dmDisplayFrequency<30 ||
                dm.dmPelsWidth!=W || dm.dmPelsHeight!=H) throw std::runtime_error("primary display mode mismatch");
            const UINT ceiling=dm.dmDisplayFrequency*96/100;
            fps=fps?std::min(fps,ceiling):ceiling;
            fprintf(harnessLog,"display,%u,%u,%u,%u,%u\n",W,H,dm.dmDisplayFrequency,ceiling,fps);
        }
#endif
        if (fps<24 || fps>500) throw std::runtime_error("presentation FPS must be 24..500");
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        hz=freq.QuadPart;
        timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
        if (!timer) throw std::runtime_error("high resolution timer");
        ComPtr<IDXGIFactory5> factory;
        HR(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)));
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width=W; d.Height=H; d.Format=cf; d.SampleDesc.Count=1;
        d.BufferCount=3;
        d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        d.Scaling=DXGI_SCALING_STRETCH;
        d.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
        ComPtr<IDXGISwapChain1> base;
        bool hwnd=visible;
#ifdef FIELDS_METER
        hwnd=hwnd || flag("LAB_P4_HIDDEN");
#endif
        if (hwnd) {
#ifdef FIELDS_METER
            if (flag("LAB_P4_PLAN")) {
                window=CreateWindowExW(0,L"STATIC",L"FSR Fields P4 - Esc to stop",WS_POPUP,
                    0,0,W,H,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
                d.BufferCount=mult+1;
            } else
#endif
            window=CreateWindowExW(0,L"STATIC",L"FSR Fields replay",WS_OVERLAPPEDWINDOW,
                CW_USEDEFAULT,CW_USEDEFAULT,1280,720,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if (!window) throw std::runtime_error("presentation window");
            BOOL tearing=FALSE;
            HR(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof(tearing)));
            d.Flags=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
            if (tearing) {
                d.Flags|=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
                flags=DXGI_PRESENT_ALLOW_TEARING;
            }
            HR(factory->CreateSwapChainForHwnd(gpu.queue.Get(),window,&d,nullptr,nullptr,&base));
            HR(factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER));
            if (visible && !flag("LAB_P4_PLAN")) ShowWindow(window,SW_SHOWNOACTIVATE);
        } else {
            // No window or desktop changes. This validates Present calls, not scanout.
            HR(factory->CreateSwapChainForComposition(gpu.queue.Get(),&d,nullptr,&base));
        }
        HR(base.As(&chain));
        if (hwnd) {
            HR(chain->SetMaximumFrameLatency(1));
            latency=chain->GetFrameLatencyWaitableObject();
            if (!latency) throw std::runtime_error("swap chain waitable object");
        }
#ifdef FIELDS_METER
        if (flag("LAB_P4_PLAN")) meter.init(gpu.device.Get(),chain.Get(),mult,samples);
#endif
        fprintf(harnessLog,"presentMode,%s,%u,%lld\n",visible?"window":hwnd?"hidden":"composition",fps,hz);
    }

    void copy(ID3D12GraphicsCommandList* list,ID3D12Resource* image) {
        if (window) {
            MSG msg;
            while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!IsWindow(window)) throw std::runtime_error("presentation window closed");
            if (GetAsyncKeyState(VK_ESCAPE)&0x8000) throw std::runtime_error("presentation cancelled");
            if (WaitForSingleObject(latency,2000)!=WAIT_OBJECT_0)
                throw std::runtime_error("presentation queue timeout");
        }
        ComPtr<ID3D12Resource> back;
        HR(chain->GetBuffer(chain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&back)));
        bar(list,image,uav,src);
        bar(list,back.Get(),D3D12_RESOURCE_STATE_PRESENT,dest);
        list->CopyResource(back.Get(),image);
        bar(list,back.Get(),dest,D3D12_RESOURCE_STATE_PRESENT);
        bar(list,image,src,uav);
    }

    void present(unsigned f,unsigned phase) {
        LONGLONG lead=0;
        bool unlimited=false;
#ifdef FIELDS_METER
        if (meter.begin(f-warmup,phase)) index=0;
        lead=meter.advance(phase,hz/fps);
        unlimited=meter.unrestricted();
#endif
        const auto start=now();
        if (!index || unlimited) epoch=start;
        if (unlimited) index=0;
        auto deadline=epoch+LONGLONG(index*hz/fps);
        // Rebase after a stall. Never catch up by firing several Presents at once.
        bool late=(start-deadline)>hz/(4*fps);
        if (late) {
            index=0;
            epoch=deadline=start;
        }
        while (!unlimited) {
            const auto left=deadline-lead-now();
            if (left<=0) break;
            const auto us=left*1000000/hz;
            if (us<=150) {
                YieldProcessor();
                continue;
            }
            LARGE_INTEGER due;
            due.QuadPart=-(us-100)*10;
            if (!SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE) ||
                WaitForSingleObject(timer,2000)!=WAIT_OBJECT_0)
                throw std::runtime_error("presentation timer");
        }
        const auto wake=now();
        if (wake-deadline>hz/(4*fps)) {
            late=true;
            epoch=wake;
            index=0;
        }
#ifdef FIELDS_METER
        if (late) meter.discontinuity=true;
        meter.notify(chain.Get(),f,phase,late?wake:deadline,fps);
#endif
        const auto before=now();
        HRESULT status=chain->Present(0,flags);
        HR(status);
        const auto after=now();
        fprintf(harnessLog,"present,%u,%u,%lld,%lld,%lld,%d,%u\n",
                f,phase,deadline,before,after,int(late),unsigned(status));
        ++index;
    }
};
