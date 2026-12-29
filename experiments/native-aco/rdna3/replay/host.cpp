#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cstdio>
#include <chrono>
#include <thread>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>
#include "NGX.h"
#include "optiscaler_plugin.h"
#include "parameters.h"

static FILE* harnessLog = fopen("host-only.csv","wb");
using Microsoft::WRL::ComPtr;
using Res = ComPtr<ID3D12Resource>;
using State = D3D12_RESOURCE_STATES;
unsigned settingU(const char* s,unsigned n){ return getenv(s)?atoi(getenv(s)):n; }
const unsigned W=settingU("TEST_W",2560), H=settingU("TEST_H",1440), RW=settingU("TEST_X",1707), RH=settingU("TEST_Y",961);
const bool padded=getenv("LAB_PAD")!=nullptr;
const auto cf=DXGI_FORMAT(settingU("TEST_FMT",24));
constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, dest=D3D12_RESOURCE_STATE_COPY_DEST,
               src=D3D12_RESOURCE_STATE_COPY_SOURCE, rt=D3D12_RESOURCE_STATE_RENDER_TARGET,
               uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

void check(HRESULT value, const char* op) {
    if (FAILED(value)) { fprintf(stderr,"%s: %08x\n",op,unsigned(value)); throw std::runtime_error(op); }
}
#define HR(expr) check((expr),#expr)
void bar(ID3D12GraphicsCommandList* list, ID3D12Resource* r, State before, State after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    list->ResourceBarrier(1,&b);
}
#include <fstream>
#include <cmath>
#include <algorithm>
#include "gpu.h"
static bool flag(const char* name) {return getenv(name)!=nullptr;}
static const bool hud=flag("LAB_HUD"),forwardZ=flag("LAB_FORWARD"),zeroJ=flag("LAB_ZERO"),mvJ=flag("LAB_JITTER");
#include "street.h"
#include "audit.h"
#ifdef GFX1201_REPLAY
#include "../../rdna4/traffic.h"
#endif
template<class Fn> Fn symbol(HMODULE dll, const char* name) {
    auto proc=GetProcAddress(dll,name);
    if (!proc) throw std::runtime_error(name);
    return reinterpret_cast<Fn>(proc);
}
void ngx(NGXResult result) {
    if (result!=NGX_SUCCESS) {
        fprintf(stderr,"NGX returned %08x\n",result);
        throw std::runtime_error("NGX");
    }
}
static unsigned number(const wchar_t* text,unsigned lo,unsigned hi) {
    wchar_t* end=nullptr; unsigned long n=wcstoul(text,&end,10);
    if(!*text || *end || n<lo || n>hi) throw std::runtime_error("numeric argument out of range");
    return unsigned(n);
}
int wmain(int argc,wchar_t** argv) {
    try {
        if(!harnessLog) return 1;
        if(argc!=8) throw std::runtime_error("usage: street.exe DLL multiplier frames walk|fixed ao-taps 0 time|verify");
        const auto path=std::filesystem::absolute(argv[1]);
        const unsigned multi=number(argv[2],2,6), phases=multi-1, samples=number(argv[3],8,8192);
        const bool walk=std::wstring(argv[4])==L"walk", verify=std::wstring(argv[7])==L"verify";
        if((!walk && std::wstring(argv[4])!=L"fixed") || (!verify && std::wstring(argv[7])!=L"time")) throw std::runtime_error("invalid mode");
        const unsigned taps=number(argv[5],1,96);
#ifdef GFX1201_REPLAY
        const unsigned passes = number(argv[6],0,12);
#else
        number(argv[6],0,0);
#endif
        const wchar_t* extraArg=_wgetenv(L"STREET_EXTRA_VIEWS");
        const unsigned extra=extraArg?number(extraArg,0,64):0;
        constexpr unsigned warmup=64, depth=3;
        const unsigned frames=warmup+samples, stride=2+phases*2+1;
        Queue gpu;
#ifdef GFX1201_REPLAY
        Traffic traffic;
        if(passes) traffic.init(gpu, passes, phases+1);
        const std::string scene = getenv("GFX12_SCENE") ? getenv("GFX12_SCENE") : "walk";
        fprintf(harnessLog,"scene,%s\n",scene.c_str());
#endif
        const bool shared=flag("LAB_SHARED"),noReal=flag("LAB_NOREAL");
        fprintf(harnessLog,"config,%u,%u,%u,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",W,H,RW,RH,multi,0,shared,noReal,hud,forwardZ,zeroJ,mvJ,flag("LAB_UNSHARED"),flag("LAB_HALF"),flag("LAB_RAW"));
        Street street(gpu,path.parent_path()/L"tokyo.mesh");
        if(!SetDllDirectoryW(path.parent_path().c_str())) throw std::runtime_error("SetDllDirectory");
        SetEnvironmentVariableW(L"XEFG_PHYSICAL_AUDIT", L"1");
        HMODULE dll=LoadLibraryW(path.c_str());
        if(!dll) throw std::runtime_error("DLL load failed");
        auto init=symbol<NGXResult(*)(unsigned long long,const wchar_t*,ID3D12Device*,int,void*)>(dll,"NVSDK_NGX_D3D12_Init_Ext");
        ngx(init(0x1337,L".",gpu.device.Get(),0x13,nullptr));
        static OptiPluginApi menu{}; menu.size=sizeof menu; menu.version=1;
        menu.GetBool=[](OptiPlugin*,const char* key,bool fallback) {
            if(!strcmp(key,"DedicatedAco")){
                bool enabled=GetPrivateProfileIntW(L"Plugin.dlssg-to-xefg",L"DedicatedAco",1,L".\\OptiScaler.ini")!=0;
                fprintf(harnessLog,"DedicatedAco,%d\n",int(enabled));
                return enabled && !flag("LAB_OFF");
            }
            if(!strcmp(key,"Navi31DirectOutput"))return flag("LAB_DIRECT");
            if(!strcmp(key,"Navi31TailFusion"))return flag("LAB_NOFUSION") ? false : fallback;
            if(!strcmp(key,"NetworkPort"))return true;
            if(!strcmp(key,"UiInterpolation"))return !hud;
            if(!strcmp(key,"ShareFlows"))return !flag("LAB_UNSHARED");
            if(!strcmp(key,"HalfInputs"))return flag("LAB_HALF");
            return fallback;
        };
        menu.GetInt=[](OptiPlugin*,const char*,int value){ return value; };
        static OptiDrawTabFn tab;
        static bool click,disabled;
        menu.Section=[](const char*){};
        menu.Separator=[](){};
        menu.SameLine=[](){};
        menu.Spacing=[](){};
        menu.ItemTooltip=[](const char*){};
        menu.Disabled=[](bool v){disabled=v;};
        menu.Text=[](const char* t){fprintf(harnessLog,"ui,%s\n",t);};
        menu.TextColored=[](float,float,float,float,const char* t){menu.Text(t);};
        menu.TextDisabled=menu.Text;
        menu.Button=[](const char*){return false;};
        menu.Checkbox=[](const char* k,bool* v){
            if(strcmp(k,"Tail fusion (Navi 31, experimental)") || !click || disabled)return false;
            *v=!*v;fprintf(harnessLog,"switch,%d\n",*v);return true;};
        menu.SliderFloat=[](const char*,float*,float,float,const char*){return false;};
        menu.SliderInt=[](const char*,int32_t*,int32_t,int32_t,const char*){return false;};
        menu.Combo=[](const char*,int32_t*,const char* const*,int32_t,const bool*){return false;};
        menu.SetBool=[](OptiPlugin*,const char*,bool){};
        menu.SetInt=[](OptiPlugin*,const char*,int32_t){};
        menu.SaveSettings=[](OptiPlugin*){return true;};
        menu.RegisterTab=[](OptiPlugin*,const char*,const char*,OptiDrawTabFn f,void*){tab=f;return true;};
        if(!symbol<PFN_OptiPluginInit>(dll,"OptiPluginInit")(&menu,reinterpret_cast<OptiPlugin*>(&menu)))throw std::runtime_error("plugin setup");
        Parameters params; NGXHandle* handle=nullptr;
        auto create=symbol<NGXResult(*)(ID3D12GraphicsCommandList*,uint32_t,NGXParameter*,NGXHandle**)>(dll,"NVSDK_NGX_D3D12_CreateFeature");
        ngx(create(gpu.open(0),NGX_FEATURE_FRAME_GENERATION,&params,&handle)); gpu.submit(0); gpu.drain();
        auto evaluate=symbol<NGXResult(*)(ID3D12GraphicsCommandList*,NGXHandle*,NGXParameter*,void*)>(dll,"NVSDK_NGX_D3D12_EvaluateFeature");
        auto output=[&](D3D12_RESOURCE_FLAGS flags){
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,W,H,1,1,cf,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,flags};
            return gpu.create(d,D3D12_HEAP_TYPE_DEFAULT,uav);
        };
        auto readback=[&](UINT64 bytes){
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_BUFFER,0,bytes,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
            return gpu.create(d,D3D12_HEAP_TYPE_READBACK,dest);
        };
        std::array<std::vector<Res>,depth> generated;
        std::array<Res,depth> real;
        for(unsigned s=0;s<depth;++s){
            for(unsigned k=0;k<phases;++k) generated[s].push_back(output(D3D12_RESOURCE_FLAGS(settingU("TEST_FLAGS",4))));
            real[s]=output(D3D12_RESOURCE_FLAGS(settingU("TEST_FLAGS",4)));
        }
        params.Set("DLSSG.EnableInterp",1u); params.Set("DLSSG.MultiFrameCount",phases);
        params.Set("DLSSG.CameraAspectRatio",float(W)/H); params.Set("DLSSG.CameraNear",.1f);
        params.Set("DLSSG.CameraFar",140.f); params.Set("DLSSG.CameraFOV",1.f);
        params.Set("DLSSG.MvecScaleX",float(RW)); params.Set("DLSSG.MvecScaleY",float(RH));
        params.Set("DLSSG.DepthInverted",unsigned(!forwardZ));params.Set("DLSSG.MvecJittered",unsigned(mvJ)); params.Set("DLSSG.CameraUpY",1.f);
        ComPtr<ID3D12QueryHeap> stamps; D3D12_QUERY_HEAP_DESC hd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,frames*stride,0};
        HR(gpu.device->CreateQueryHeap(&hd,IID_PPV_ARGS(&stamps)));
        auto times=readback(UINT64(frames)*stride*8); UINT64 rate;
        HR(gpu.queue->GetTimestampFrequency(&rate));
        auto stamp=[&](auto* list,unsigned idx){ list->EndQuery(stamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,idx); };
        UINT64 submitted[depth]{}; ImageAudit audit;
        auto wait=[&](UINT64 value) {
            if(gpu.fence->GetCompletedValue()<value) {
                HR(gpu.fence->SetEventOnCompletion(value,gpu.event));
                if(WaitForSingleObject(gpu.event,60000)!=WAIT_OBJECT_0)throw std::runtime_error("GPU timeout");
            }
            HR(gpu.device->GetDeviceRemovedReason());
        };
        LARGE_INTEGER start{},end{},freq{}; QueryPerformanceFrequency(&freq);
#ifdef GFX1201_REPLAY
        const bool profile = flag("GFX12_PROFILE");
        auto begin = profile ? symbol<void(*)(ID3D12Device*)>(dll,"PortProfileBegin") : nullptr;
        auto resolve = profile ? symbol<void(*)(ID3D12GraphicsCommandList*)>(dll,"PortProfileResolve") : nullptr;
        auto report = profile ? symbol<void(*)(UINT64,int,int)>(dll,"PortProfilePrint") : nullptr;
        const bool tensors = flag("GFX12_TENSORS");
        const bool switchCounts = flag("GFX12_SWITCH");
        const bool customTime = flag("LAB_CUSTOM_TIME");
        if(customTime && !verify) throw std::runtime_error("Time override is for verification only");
        if(switchCounts && (!verify || multi!=6 || profile || passes))
            throw std::runtime_error("Multiplier transitions require unprofiled 6x verification");
        auto startAudit = tensors ? symbol<void(*)()>(dll,"PortAuditBegin") : nullptr;
        auto endAudit = tensors ? symbol<void(*)()>(dll,"PortAuditEnd") : nullptr;
#endif
        for(unsigned f=0;f<frames;++f){
            if(f==2) Sleep(settingU("TEST_SETTLE_MS",1800));
            const unsigned base=(f%frames)*stride;
            if((f==16 || f==40) && flag("LAB_TAB")){gpu.drain();click=flag("LAB_TOGGLE");tab(nullptr);click=false;} if(f==frames-1 || f==32)tab(nullptr); if(f==warmup){gpu.drain();QueryPerformanceCounter(&start);}
            const unsigned slot=f%depth; wait(submitted[slot]); gpu.slot=slot;
#ifdef GFX1201_TRAFFIC_TRACE
            if(passes && f==warmup) traffic.calibrate(gpu,"begin");
            if(passes && f>=depth) traffic.report(f-depth);
#endif
            auto view=makeView(f,walk,taps);
            unsigned extraDraws=extra;
            if(zeroJ)view.timing.z=view.timing.w=0;
            view.pad=64*unsigned(flag("LAB_PIXEL_MV"))+unsigned(forwardZ)+4*unsigned(mvJ)+8*(f%8);
#ifdef GFX1201_REPLAY
            if(scene=="dense") view.pad|=128;
            if(scene=="cross") view.pad|=256;
            if(flag("GFX12_VARIABLE")) {
                // Vary only the offscreen work. The final input frame stays
                // identical to the one read back in the verification arm.
                constexpr unsigned draws[]={3,5,9,6,4,10,14,8,5,4,7,3};
                extraDraws=draws[(f%period)/40];
                fprintf(harnessLog,"views,%u,%u\n",f,extraDraws);
            }
            if(scene=="cut" && f>=68) {
                auto cameraAfterCut=[](float t) {
                    return Vec4{2.f,6.f,-8.f,.8f*sinf(5*t)};
                };
                view.cam=cameraAfterCut(view.timing.x);
                view.prev=f==68 ? view.cam : cameraAfterCut(view.timing.y);
                if(f==68) fprintf(harnessLog,"cut,%u\n",f);
            }
            if(passes) traffic.begin(gpu,f,0);
#endif
            auto draw=gpu.open(0); stamp(draw,base);
            for(unsigned j=0;j<extraDraws;++j){
                auto auxiliary=view; auxiliary.cam.w+=(float(j%7)-3.f)*.065f;
                auxiliary.prev.w+=(float(j%7)-3.f)*.065f;
#ifdef GFX1201_REPLAY
                if(flag("GFX12_VARIABLE")) auxiliary.taps=8+8*((j+f/16)%4);
#endif
                street.draw(draw,f,auxiliary);
            }
            street.draw(draw,f,view); stamp(draw,base+1); gpu.submit(0);

            auto& in=street.input[f%2];
            params.Set("DLSSG.Reset",unsigned(f==0)); params.Set("DLSSG.Backbuffer",in.color.Get());
#ifdef GFX1201_REPLAY
            if((flag("GFX12_RESET") || scene=="cut") && f==68) params.Set("DLSSG.Reset",1u);
#endif
            if(hud)params.Set("DLSSG.HUDLess",in.clean.Get());params.Set("DLSSG.Depth",padded?street.zbuffer.Get():in.depth.Get());
            unsigned dx=flag("LAB_DRS") && f%4>=2?RW-16:RW,dy=flag("LAB_DRS") && f%4>=2?RH-9:RH;
            params.Set("DLSSG.DepthSubrectWidth",dx); params.Set("DLSSG.DepthSubrectHeight",dy);
            params.Set("DLSSG.MVecsSubrectWidth",flag("LAB_BADMV")?dx-1:dx);params.Set("DLSSG.MVecsSubrectHeight",dy);
            params.Set("DLSSG.MvecScaleX",flag("LAB_PIXEL_MV")?1.f:float(dx));params.Set("DLSSG.MvecScaleY",flag("LAB_PIXEL_MV")?1.f:float(dy));
            if(flag("LAB_BADHUD")){params.Set("DLSSG.HUDLessSubrectWidth",W-1);params.Set("DLSSG.HUDLessSubrectHeight",H);} params.Set("DLSSG.MVecs",in.motion.Get());
            params.Set("DLSSG.JitterOffsetX",view.timing.z); params.Set("DLSSG.JitterOffsetY",view.timing.w);
            params.Set("DLSSG.CameraRightX",cosf(view.cam.w)); params.Set("DLSSG.CameraRightZ",-sinf(view.cam.w));
            params.Set("DLSSG.CameraFwdX",sinf(view.cam.w)); params.Set("DLSSG.CameraFwdZ",cosf(view.cam.w));
            params.Set("DLSSG.CameraPosX",view.cam.x); params.Set("DLSSG.CameraPosY",view.cam.y); params.Set("DLSSG.CameraPosZ",view.cam.z);
#ifdef GFX1201_REPLAY
            constexpr unsigned pattern[]={4,2,3,4,5,6,4,4};
            const unsigned activePhases=switchCounts ? pattern[f%8]-1 : phases;
            if(switchCounts) {
                params.Set("DLSSG.MultiFrameCount",activePhases);
                fprintf(harnessLog,"multiplier,%u,%u\n",f,activePhases+1);
            }
#else
            const unsigned activePhases=phases;
#endif
            for(unsigned k=0;k<activePhases;++k){
#ifdef GFX1201_REPLAY
                if(passes) traffic.begin(gpu,f,k+1);
                if(customTime) params.Set("FrameInterpolation.InterpolationTime",(k+0.75f)/(activePhases+1));
#endif
                auto cmd=gpu.open(k+1); unsigned idx=base+2+k*2; stamp(cmd,idx);
                params.Set("DLSSG.MultiFrameIndex",k+1); params.Set("DLSSG.OutputReal",shared?generated[slot][k].Get():((!noReal && k==0)?real[slot].Get():nullptr));
                params.Set("DLSSG.OutputInterpolated",generated[slot][k].Get());
#ifdef GFX1201_REPLAY
                if(profile && f>=warmup) begin(gpu.device.Get());
                if(tensors && f>=warmup) startAudit();
#endif
                LARGE_INTEGER a,b;QueryPerformanceCounter(&a);
                ngx(evaluate(cmd,handle,&params,nullptr));
                QueryPerformanceCounter(&b);stamp(cmd,idx+1);
                fprintf(harnessLog,"cpu,%u,%u,%lld,%lld\n",f,k+1,a.QuadPart,b.QuadPart);
#ifdef GFX1201_REPLAY
                if(profile && f>=warmup) resolve(cmd);
                LARGE_INTEGER submitStart{},submitEnd{};
                QueryPerformanceCounter(&submitStart);
#endif
                gpu.submit(k+1);
#ifdef GFX1201_REPLAY
                QueryPerformanceCounter(&submitEnd);
                fprintf(harnessLog,"submit,%u,%u,%lld,%lld\n",f,k+1,submitStart.QuadPart,submitEnd.QuadPart);
                if(profile && f>=warmup) { gpu.drain(); report(rate,f,k+1); }
                if(tensors && f>=warmup) { if(!profile) gpu.drain(); endAudit(); }
#endif
            }
#ifdef GFX1201_REPLAY
            if(passes) traffic.join(gpu,f);
#endif
            auto finish=gpu.open(6);
            for(unsigned q=2+2*activePhases;q<stride;++q) stamp(finish,base+q);
            finish->ResolveQueryData(stamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,base,stride,times.Get(),UINT64(base)*8);
            gpu.submit(6);
            bool sample=verify && (f>=warmup || (flag("LAB_COLD") && f<4));
            if(sample) {
                std::vector<ImageAudit::Image> images;
                for(unsigned k=0;k<activePhases;++k) images.push_back({generated[slot][k].Get(),uav});
                if(!noReal&&!shared)images.push_back({real[slot].Get(),uav});
                images.push_back({in.color.Get(),read}); images.push_back({padded?street.zbuffer.Get():in.depth.Get(),dest}); images.push_back({in.motion.Get(),dest});
                if(hud)images.push_back({in.clean.Get(),dest});audit.copy(gpu.device.Get(),gpu.open(7),images,readback); gpu.submit(7);
            }
            submitted[slot]=++gpu.value; HR(gpu.queue->Signal(gpu.fence.Get(),gpu.value));
            if(sample){wait(submitted[slot]);audit.report(f,activePhases+unsigned(!noReal&&!shared)); std::fflush(harnessLog);}
        }
        gpu.drain(); QueryPerformanceCounter(&end);
#ifdef GFX1201_TRAFFIC_TRACE
        if(passes) {
            traffic.calibrate(gpu,"end");
            for(unsigned f=frames-depth;f<frames;++f) traffic.report(f);
        }
#endif
        fprintf(harnessLog,"cpurate,%lld\n",freq.QuadPart);
        fprintf(harnessLog,"wall,%u,%.9f\n",samples,double(end.QuadPart-start.QuadPart)/freq.QuadPart);
        UINT64* ticks; HR(times->Map(0,nullptr,reinterpret_cast<void**>(&ticks)));
        fprintf(harnessLog,"rate,%llu\n",rate);
        for(unsigned f=0;f<frames;++f) {
            fprintf(harnessLog,"ticks,%u",f);
            for(unsigned k=0;k<stride;++k)fprintf(harnessLog,",%llu",ticks[f*stride+k]); fprintf(harnessLog,"%s\n","");
        }
        D3D12_RANGE none{}; times->Unmap(0,&none);
        ngx(symbol<NGXResult(*)(NGXHandle*)>(dll,"NVSDK_NGX_D3D12_ReleaseFeature")(handle));
        ngx(symbol<NGXResult(*)()>(dll,"NVSDK_NGX_D3D12_Shutdown")());
        fprintf(harnessLog,"%s\n","DONE"); return 0;
    } catch(const std::exception& e){ fprintf(stderr,"street benchmark: %s\n",e.what()); }
      catch(...){ fputs("street benchmark failed\n",stderr); }
    return 1;
}
