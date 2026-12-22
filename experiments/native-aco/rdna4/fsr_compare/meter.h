#pragma once
// Optional dependency of the replay host only. Use the same ABI as the local
// OptiScaler tree, never install hooks or change system/driver preferences.
#include <AmdExtFlipMeter.h>

struct ReplayMeter {
    ComPtr<IAmdExtFlipMeter> api;
    AmdExtFlipMeterCaps caps{};
    AmdExtFlipMeterConfig config{};
    unsigned n=0, length=0, block=0;
    std::string plan;
    char mode=0;
    bool configured=false, discontinuity=true;

    void init(ID3D12Device* dev, IDXGISwapChain3* chain, unsigned mult, unsigned samples) {
        n=mult;
        plan=getenv("LAB_P4_PLAN");
        if (plan.empty() || plan.find_first_not_of("SLEIUD")!=std::string::npos ||
            samples%plan.size() || samples/plan.size()<8 || n<3 || n>6)
            throw std::runtime_error("invalid presentation plan");
        length=unsigned(samples/plan.size());
        fprintf(harnessLog,"plan,%s,%u,%u,%lu\n",plan.c_str(),length,n,GetCurrentProcessId());
        if (plan.find_first_of("IED")==std::string::npos) return;
        auto module=GetModuleHandleW(L"amdxc64.dll");
        auto create=module?reinterpret_cast<PFN_AmdExtD3DCreateInterface>(
            GetProcAddress(module,"AmdExtD3DCreateInterface")):nullptr;
        if (!create) throw std::runtime_error("AMD driver extension unavailable");
        ComPtr<IAmdExtD3DFactory> factory;
        HR(create(dev,IID_PPV_ARGS(&factory)));
        HR(factory->CreateInterface(chain,IID_PPV_ARGS(&api)));
        caps.status=AmdExtFlipMeterStatus_NotAvailable;
        HR(api->GetCaps(0,&caps,sizeof(caps)));
        fprintf(harnessLog,"caps,%u,%u,%u\n",caps.supportedModes,caps.maxGeneratedFrames,caps.status);
        if (caps.status || caps.maxGeneratedFrames<n-1 ||
            !(caps.supportedModes&AmdExtFlipMeterCaps_Mode1) ||
            (caps.supportedModes&AmdExtFlipMeterCaps_DoNotEnable))
            throw std::runtime_error("Frame Index not supported for this multiplier");
        config.generatedFrames=n-1;
        if (caps.supportedModes&AmdExtFlipMeterCaps_FlipTimer) config.flags|=AmdExtFlipMeterConfig_AllowFlipTimer;
        if (caps.supportedModes&AmdExtFlipMeterCaps_Bit5) config.flags|=AmdExtFlipMeterConfig_Bit1;
        if (caps.supportedModes&AmdExtFlipMeterCaps_Bit6) config.flags|=AmdExtFlipMeterConfig_Bit2;
    }

    bool disable() noexcept {
        if (!configured) return true;
        config.mode=AmdExtFlipMeterMode_Off;
        auto hr=api->SetConfig(&config);
        fprintf(harnessLog,"meterOff,%u,%u,%u\n",block,unsigned(hr),config.status);
        configured=FAILED(hr) || config.status!=0;
        return !configured;
    }

    bool begin(unsigned ordinal, unsigned phase) {
        if (!length || phase!=1 || ordinal%length) return false;
        if (!disable()) throw std::runtime_error("Frame Index disable failed");
        block=ordinal/length;
        mode=plan.at(block);
        discontinuity=true;
        if (mode=='I' || mode=='E' || mode=='D') {
            config.mode=AmdExtFlipMeterMode_FrameIndex;
            config.status=AmdExtFlipMeterStatus_NotAvailable;
            HR(api->SetConfig(&config));
            configured=true;
            AmdExtFlipMeterConfig actual{};
            HR(api->GetConfig(&actual));
            fprintf(harnessLog,"meterOn,%u,%u,%u,%u,%u,%u\n",block,actual.mode,
                    actual.generatedFrames,config.pacerType,config.status,actual.status);
            if (config.status || actual.status || actual.mode!=AmdExtFlipMeterMode_FrameIndex ||
                actual.generatedFrames!=n-1) throw std::runtime_error("Frame Index readback mismatch");
        }
        fprintf(harnessLog,"block,%u,%c,%u\n",block,mode,ordinal);
        return true;
    }

    // S = software deadlines. L = early submission control. I = same early
    // submission with Frame Index. E = Frame Index at exact deadlines.
    LONGLONG advance(unsigned phase,LONGLONG period) const {
        return phase>1 && (mode=='L' || mode=='I')?period/2:0;
    }

    // U and D remove the CPU deadline. D still supplies the driver with
    // a nominal frame duration, but neither branch sleeps to enforce it.
    bool unrestricted() const { return mode=='U' || mode=='D'; }

    void notify(IDXGISwapChain3* chain,unsigned f,unsigned phase,LONGLONG target,UINT fps) {
        if (!configured) return;
        ComPtr<ID3D12Resource> buffer;
        HR(chain->GetBuffer(chain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&buffer)));
        AmdExtFlipMeterPresentInfo info{};
        info.presentId=f;
        info.targetQpc=target;
        info.framesLeft=n-phase;
        info.frameTimeNs=UINT(1000000000ull*n/fps);
        if (discontinuity) info.flags=AmdExtFlipMeterPresent_Discontinuity;
        UINT32 status=AmdExtFlipMeterStatus_NotAvailable;
        const HRESULT hr=api->Present(buffer.Get(),&info,&status);
        fprintf(harnessLog,"meter,%u,%u,%u,%u,%u,%u\n",f,phase,info.framesLeft,info.flags,unsigned(hr),status);
        // The driver may not have latched the new mode on the first present.
        // Keep the DXGI stream running and flag every rejection in the report.
        if (FAILED(hr) && hr!=E_FAIL) check(hr,"AMD Frame Index Present");
        if (phase==n) discontinuity=false;
    }
};
