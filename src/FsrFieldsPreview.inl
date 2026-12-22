// Private RDNA4 test build, selected only by FSR_FIELDS_PREVIEW.
// Included after FrameGenerator's capture helpers, no extra exports.
#include <bcrypt.h>
#include <fstream>
#include <map>
#include <stdexcept>
#include "api/include/dx12/ffx_api_dx12.h"
#include "api/include/ffx_api_loader.h"
#include "framegeneration/include/ffx_framegeneration.h"
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"dxguid.lib")

namespace FsrPreview {
using Res=ComPtr<ID3D12Resource>;
using State=D3D12_RESOURCE_STATES;
constexpr auto read=BackbufferState, src=D3D12_RESOURCE_STATE_COPY_SOURCE, dest=InputState, uav=OutputState;
inline void bar(ID3D12GraphicsCommandList* c, ID3D12Resource* r,State a,State b) { Barrier(c,r,a,b); }
#define HR(x) do { if (FAILED(x)) throw std::runtime_error(#x); } while(0)
#define MLFG_FIELDS
#include "../experiments/native-aco/rdna4/fsr_compare/probe.h"
#include "../experiments/native-aco/rdna4/fsr_compare/field.h"
#undef MLFG_FIELDS
#undef HR

void require(bool ok,const char* detail) {
    if (!ok) throw std::runtime_error(detail);
}

bool pinned(const std::filesystem::path& file,const char* digest) {
    std::ifstream stream(file,std::ios::binary|std::ios::ate);
    if (!stream || stream.tellg()<=0 || stream.tellg()>64*1024*1024) return false;
    std::vector<BYTE> data(size_t(stream.tellg()));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(data.data()),data.size())) return false;
    BYTE value[32]{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),ULONG(data.size()),value,32)) return false;
    std::string hex;
    for (auto b:value) hex+=std::format("{:02x}",unsigned(b));
    return hex==digest;
}

struct Runtime {
    ffxFunctions api{};
    std::filesystem::path core;
    HMODULE loader{};
    Runtime() {
        auto folder=ThisModulePath().parent_path();
        if (!std::filesystem::exists(folder/L"amd_fidelityfx_loader_dx12.dll"))
            folder=folder.parent_path().parent_path().parent_path();
        const auto name=folder/L"amd_fidelityfx_loader_dx12.dll";
        core=folder/L"amd_fidelityfx_framegeneration_dx12.dll";
        require(pinned(name,"e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb"),"unverified AMD loader");
        require(pinned(core,"e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6"),"unverified AMD FG DLL");
        loader=LoadLibraryExW(name.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        require(loader && std::filesystem::equivalent(ModulePath(loader),name),"AMD loader path");
        ffxLoadFunctions(&api,loader);
        require(api.Query && api.CreateContext && api.DestroyContext && api.Configure && api.Dispatch,"AMD loader API");
    }
};

inline Runtime& runtime() {
    static Runtime loaded;
    return loaded;
}
inline void check(uint32_t rc,const char* where) {
    if(rc) throw std::runtime_error(std::format("{} returned {}",where,rc));
}
struct Profile {
    UINT w,h,rw,rh,flags;
    bool operator==(const Profile&) const=default;
};
}

struct FrameGenerator::Preview {
    FsrPreview::Profile size{};
    ffxContext ctx{};
    ffxFunctions api{};
    FsrPreview::ProbeData fields;
    FsrPreview::Anchor compose;
    struct {ComPtr<ID3D12Device> device; UINT slot=0;} gpu;
    struct {struct {ComPtr<ID3D12Resource> color;} input[2];} history;
    UINT64 id=0;
    UINT count=0,next=1,serial=0;
    bool reset=true;
#ifdef FSR_FIELDS_P3
    bool protectHud=false;
#endif
    ~Preview() { if (ctx) api.DestroyContext(&ctx,nullptr); }

    void init(ID3D12Device* device,FsrPreview::Profile profile) {
        using namespace FsrPreview;
        size=profile;
        gpu.device=device;
        auto& rt=runtime();
        api=rt.api;
        uint64_t n=0;
        ffxQueryDescGetVersions query{};
        query.header.type=FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        query.createDescType=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
        query.device=device; query.outputCount=&n;
        check(api.Query(nullptr,&query.header),"query versions");
        require(n && n<=64,"provider count");
        std::vector<uint64_t> versions(n);
        std::vector<const char*> names(n);
        query.versionIds=versions.data(); query.versionNames=names.data();
        check(api.Query(nullptr,&query.header),"list versions");
        constexpr uint64_t wanted=0xf600000001000002ULL;
        require(n && n<=versions.size(),"invalid FG version list");
        versions.resize(size_t(n));
        if (std::ranges::find(versions,wanted)==versions.end()) {
            for (size_t i=0;i<versions.size();++i)
                Log::Warn("FSR Fields " FIELDS_VERSION " | available FG {:#018x} {}",versions[i],names[i]?names[i]:"(unnamed)");
            throw std::runtime_error("FSR FG 4.0.2 unavailable");
        }
        ffxOverrideVersion selected{{FFX_API_DESC_TYPE_OVERRIDE_VERSION},wanted};
        ffxCreateContextDescFrameGenerationVersion version{
            {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION,&selected.header},FFX_FRAMEGENERATION_VERSION};
        ffxCreateBackendDX12Desc dx{{FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12,&version.header},device};
        ffxCreateContextDescFrameGeneration desc{{FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION,&dx.header}};
        desc.displaySize={size.w,size.h}; desc.maxRenderSize={size.rw,size.rh};
        desc.flags=size.flags; desc.backBufferFormat=FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
        check(api.CreateContext(&ctx,&desc.header,nullptr),"create context");
        ffxQueryGetProviderVersion active{{FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION}};
        // OptiScaler 765fda1d routes this query using the word following
        // the header, like GetVersions.createDescType. Zero asks its generic
        // version helper for an upscaler version. Give it the FG effect tag.
        // This isn't a provider ID: only the runtime can supply a valid one.
        static_assert(offsetof(ffxQueryGetProviderVersion,versionId)==sizeof(ffxApiHeader));
        active.versionId=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
        check(api.Query(&ctx,&active.header),"active provider");
        Log::Info("FSR Fields " FIELDS_VERSION " | requested FG {:#018x} | active {:#018x} {}",
                  wanted,active.versionId,active.versionName?active.versionName:"(unnamed)");
        require(active.versionId==wanted && active.versionName && strstr(active.versionName,"4.0.2"),"wrong provider");
        auto loaded=GetModuleHandleW(rt.core.c_str());
        require(loaded && std::filesystem::equivalent(ModulePath(loaded),rt.core),"AMD core path");
        Log::Info("FSR Fields " FIELDS_VERSION " | provider 4.0.2 | {}x{} -> {}x{} | flags {} | HDR10 {}",
                  size.rw,size.rh,size.w,size.h,size.flags,bool(size.flags&FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE));
    }

    void allocateFields() {
        if (compose.pipeline) return;
        fields.width=compose.W=size.w;
        fields.height=compose.H=size.h;
        auto alloc=[&](D3D12_RESOURCE_FLAGS flags) {
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,size.w,size.h,1,1,DXGI_FORMAT_R10G10B10A2_UNORM,
                                  {1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,flags};
            auto r=CreateTexture(gpu.device.Get(),d,flags==D3D12_RESOURCE_FLAG_NONE?BackbufferState:OutputState,L"FSR Fields P1");
            FsrPreview::require(r!=nullptr,"private frame allocation");
            return r;
        };
        for (auto& h:history.input) h.color=alloc(D3D12_RESOURCE_FLAG_NONE);
        compose.init(gpu.device.Get(),alloc);
    }

    void start(ID3D12GraphicsCommandList* cmd,const NGXParameter& p,ID3D12Resource* bb,
               ID3D12Resource* out,UINT phases,bool cut) {
        using namespace FsrPreview;
        auto depth=p.GetOr<ID3D12Resource*>("DLSSG.Depth",nullptr);
        auto mv=p.GetOr<ID3D12Resource*>("DLSSG.MVecs",nullptr);
        const bool multi=phases>1;
        if (multi) allocateFields();
        const bool changed=count!=phases || reset;
        reset=cut || id==0 || (count==1 && multi);
        count=phases;
        next=1;
        gpu.slot=UINT(id%Anchor::slots);
        serial=UINT(id%2)+2;
        if (multi) Copy(cmd,history.input[serial%2].color.Get(),BackbufferState,bb,BackbufferState);
        ffxConfigureDescFrameGeneration g{{FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION}};
        g.flags=FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
        g.frameGenerationEnabled=true; g.frameID=id; g.generationRect={0,0,int(size.w),int(size.h)};
        check(api.Configure(&ctx,&g.header),"configure");
        ffxDispatchDescFrameGenerationPrepareV2 prep{{FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2}};
        prep.commandList=cmd; prep.frameID=id; prep.reset=reset;
        prep.renderSize={size.rw,size.rh};
        prep.motionVectorScale={p.GetOr("DLSSG.MvecScaleX",1.f),p.GetOr("DLSSG.MvecScaleY",1.f)};
        prep.jitterOffset={p.GetOr("DLSSG.JitterOffsetX",0.f),p.GetOr("DLSSG.JitterOffsetY",0.f)};
        prep.frameTimeDelta=p.GetOr("DLSSG.FrameTimeDeltaInMsec",1000.f/60.f);
        if (!(prep.frameTimeDelta>0 && prep.frameTimeDelta<1000)) prep.frameTimeDelta=1000.f/60.f;
        prep.cameraNear=p.GetOr("DLSSG.CameraNear",.1f);
        prep.cameraFar=p.GetOr("DLSSG.CameraFar",1000.f);
        if (!(prep.cameraNear>0 && std::isfinite(prep.cameraNear))) prep.cameraNear=.1f;
        if (size.flags&FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE) prep.cameraFar=prep.cameraNear+1.f;
        prep.cameraFovAngleVertical=p.GetOr("DLSSG.CameraFOV",1.f);
        if (!(prep.cameraFovAngleVertical>0 && prep.cameraFovAngleVertical<3.142f)) prep.cameraFovAngleVertical=1.f;
        prep.viewSpaceToMetersFactor=1.f;
        auto vector=[&](float* dst,const char* key) {
            auto v=GetVector(p,key); dst[0]=v.x;dst[1]=v.y;dst[2]=v.z;
        };
        vector(prep.cameraPosition,"CameraPos"); vector(prep.cameraRight,"CameraRight");
        vector(prep.cameraUp,"CameraUp"); vector(prep.cameraForward,"CameraFwd");
        prep.depth=ffxApiGetResourceDX12(depth);
        prep.motionVectors=ffxApiGetResourceDX12(mv);
        ffxDispatchDescFrameGeneration dispatch{{FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION}};
        dispatch.commandList=cmd; dispatch.frameID=id; dispatch.reset=reset;
        dispatch.presentColor=ffxApiGetResourceDX12(bb);
        dispatch.outputs[0]=ffxApiGetResourceDX12(multi?compose.middle[gpu.slot%3].Get():out,FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.numGeneratedFrames=1; dispatch.generationRect=g.generationRect;
        const bool hdr=size.flags&FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE;
        dispatch.backbufferTransferFunction=hdr?FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ:FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dispatch.minMaxLuminance[1]=hdr?1000.f:100.f;
        ProbeList list(cmd,fields);
        fields.captured=false;
#ifdef FSR_FIELDS_P3
        fields.omitMidpoint=!reset && (phases==2 || phases==4);
        protectHud=multi && Plugin::options.fsrStaticHud.load();
#endif
        if (multi && !reset) dispatch.commandList=static_cast<ID3D12GraphicsCommandList*>(&list);
        Barrier(cmd,depth,InputState,BackbufferState);
        Barrier(cmd,mv,InputState,BackbufferState);
        auto before=api.Dispatch(&ctx,&prep.header);
        auto result=before?before:api.Dispatch(&ctx,&dispatch.header);
        Barrier(cmd,mv,BackbufferState,InputState);
        Barrier(cmd,depth,BackbufferState,InputState);
        check(result,"generate");
        require(!multi || reset || fields.captured,"pass190 unavailable");
        if (id<2 || changed || cut || id%1800==0)
            Log::Info("FSR Fields " FIELDS_VERSION " | {}x | id {} | reset {} | captured {} | phase count {}",
                      phases+1,id,reset,fields.captured,phases);
        ++id;
    }
};

bool FrameGenerator::TryPreview(ID3D12GraphicsCommandList* cmd,const NGXParameter& p,unsigned index,unsigned count) {
    using namespace FsrPreview;
    auto bb=p.GetOr<ID3D12Resource*>("DLSSG.Backbuffer",nullptr);
    auto output=p.GetOr<ID3D12Resource*>("DLSSG.OutputInterpolated",nullptr);
    auto real=p.GetOr<ID3D12Resource*>("DLSSG.OutputReal",nullptr);
    auto depth=p.GetOr<ID3D12Resource*>("DLSSG.Depth",nullptr);
    auto mv=p.GetOr<ID3D12Resource*>("DLSSG.MVecs",nullptr);
    if (index==1) {
        previewBatch=false;
        // Sample once. The menu may change between two generated frames.
        const bool manualXe=count>1 && !Plugin::options.fsrFieldsMfg.load();
        if (manualXe!=previewManualXe) {
            previewManualXe=manualXe;
            Timing::ResetWindow(true);
            Log::Info("FSR Fields " FIELDS_VERSION " | {}x | selected by menu {}",count+1,
                      manualXe?"XeFG":count==1?"native FSR 2x":"FSR Fields");
        }
        if (manualXe) {
            previewReset=true;
            return false;
        }
        if (previewDisabled || acoDevice.expected!=WaveMatrix::AmdLayout::Rdna4 ||
            D3D12OnVk::IsDevice(device.Get())) return false;
        auto color=bb->GetDesc(),z=depth->GetDesc(),m=mv->GetDesc(),o=output->GetDesc();
        auto full=[&](const char* key,ID3D12Resource* r) {
            auto rect=Subrect(p,key,r);
            auto desc=r->GetDesc();
            return !rect.base.x && !rect.base.y && rect.size.x==desc.Width && rect.size.y==desc.Height &&
                desc.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.SampleDesc.Count==1 &&
                desc.MipLevels==1 && desc.DepthOrArraySize==1 && !(desc.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
        };
        // HUDLess is optional with UI interpolation. P3 validates it separately
        // on each phase before using it to identify static overlay pixels.
        auto hud=p.GetOr<ID3D12Resource*>("DLSSG.HUDLess",nullptr);
        Plugin::hudlessProvided=hud!=nullptr;
        const bool useHud=hud && !Plugin::options.uiInterpolation;
        const bool shapes=full("Backbuffer",bb) && full("MVecs",mv) && full("Depth",depth);
        const bool supported=((color.Width==3840 && color.Height==2160) || (color.Width==2560 && color.Height==1440)) &&
            color.Format==DXGI_FORMAT_R10G10B10A2_UNORM && o.Format==color.Format && o.Width==color.Width &&
            o.Height==color.Height && (o.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) &&
            output!=bb && shapes && (!real || (real!=depth && real!=mv && real!=hud)) &&
            z.Format==DXGI_FORMAT_R32_FLOAT && m.Format==DXGI_FORMAT_R16G16_FLOAT &&
            z.Width==m.Width && z.Height==m.Height && z.Width<=color.Width && z.Height<=color.Height &&
            !useHud &&
            !p.GetOr<unsigned>("DLSSG.OrthoProjection",0) && !p.GetOr<unsigned>("DLSSG.MvecJittered",0) &&
            p.GetOr<unsigned>("DLSSG.DepthInverted",0) && p.GetOr("FrameInterpolation.InterpolationTime",0.f)==0.f;
        if (!supported) {
            if (!previewReset || !preview) {
                static std::atomic_uint warned{};
                if (!previewReset || warned.fetch_add(1)<6) Log::Warn("FSR Fields " FIELDS_VERSION " | XeFG fallback | {}x{} fmt {} depth {}x{} fmt {} mv {}x{} fmt {} HUDLess {} useHUD {} fullSRV {} output {}x{} fmt {} flags {} inPlace {} inverted {} jittered {} ortho {} time {}",
                    color.Width,color.Height,int(color.Format),z.Width,z.Height,int(z.Format),m.Width,m.Height,int(m.Format),
                    bool(hud),useHud,shapes,o.Width,o.Height,int(o.Format),UINT(o.Flags),output==bb,
                    p.GetOr<unsigned>("DLSSG.DepthInverted",0),p.GetOr<unsigned>("DLSSG.MvecJittered",0),
                    p.GetOr<unsigned>("DLSSG.OrthoProjection",0),p.GetOr("FrameInterpolation.InterpolationTime",0.f));
            }
            previewReset=true;
            return false;
        }
        UINT flags=FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
        if (p.GetOr<unsigned>("DLSSG.ColorBuffersHDR",0)) flags|=FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE;
        float farPlane=p.GetOr("DLSSG.CameraFar",1000.f);
        if (!std::isfinite(farPlane) || !farPlane) flags|=FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE;
        Profile profile{UINT(color.Width),color.Height,UINT(z.Width),z.Height,flags};
        try {
            if (!preview || preview->size!=profile) {
                auto fresh=std::make_shared<Preview>();
                fresh->init(device.Get(),profile);
                if (preview) DeferredDestroy::Add(std::move(preview));
                preview=std::move(fresh);
                previewReset=true;
            }
        } catch (const std::exception& e) {
            Log::Warn("FSR Fields " FIELDS_VERSION " | XeFG fallback | {}",e.what());
            previewDisabled=true;
            return false;
        }
        previewBatch=true;
        if (previewReset || preview->count!=count)
            Log::Info("FSR Fields " FIELDS_VERSION " | selected {}x | HUDLess {} | UI interpolated | OutputReal {}",
                      count+1,bool(hud),!real?"none":real==output?"shared":real==bb?"input":"separate");
        // Retain both initialized pipelines across A/B switches. The first
        // capture on re-entry resets XeFG history before any phase can use it.
        if (previewReset || preview->count!=count) Timing::ResetWindow(true);
        previewXeReset=true;
    }
    if (!previewBatch) return false;
    if (real && real!=bb && real!=output) Copy(cmd,real,OutputState,bb,BackbufferState);
    try {
        require(!previewDisabled && preview!=nullptr,"aborted batch");
        auto& g=*preview;
        if (index==1) {
            g.start(cmd,p,bb,output,count,previewReset || p.GetOr<unsigned>("DLSSG.Reset",0)!=0);
            previewReset=false;
        }
        require(index==g.next && count==g.count,"phase order");
        auto o=output->GetDesc();
        require(output!=bb && o.Width==g.size.w && o.Height==g.size.h && o.Format==DXGI_FORMAT_R10G10B10A2_UNORM &&
                (o.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),"phase output shape");
        if (g.reset && count>1) Copy(cmd,output,OutputState,bb,BackbufferState);
        else if (count>1) {
            ID3D12Resource* clean=nullptr;
#ifdef FSR_FIELDS_P3
            auto hud=p.GetOr<ID3D12Resource*>("DLSSG.HUDLess",nullptr);
            if (g.protectHud && index*2!=count+1 && hud && hud!=bb && hud!=output && hud!=real && hud!=depth && hud!=mv) {
                const auto h=hud->GetDesc();
                const auto rect=Subrect(p,"HUDLess",hud);
                if (h.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && h.Format==o.Format &&
                    h.Width==o.Width && h.Height==o.Height && h.MipLevels==1 && h.DepthOrArraySize==1 &&
                    h.SampleDesc.Count==1 && !(h.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) &&
                    !rect.base.x && !rect.base.y && rect.size.x==h.Width && rect.size.y==h.Height)
                    clean=hud;
            }
            if (index==1 && (g.id==2 || g.id%1800==0))
                Log::Info("FSR Fields P3 | static HUD mask {} | omit midpoint {}",bool(clean),g.fields.omitMidpoint);
#endif
            g.compose.synth(g.gpu,cmd,g.history,g.fields.mirror,g.serial,index-1,count+1,output,clean);
        }
        ++g.next;
        Plugin::Status status{g.size.w,g.size.h,count};
        status.fsrFields=true; status.frameIndex=index;
        Plugin::Report(status);
    } catch (const std::exception& e) {
        if (!previewDisabled) Log::Warn("FSR Fields " FIELDS_VERSION " | batch cancelled, falling back to XeFG next frame | {}",e.what());
        previewDisabled=true;
        if (output!=bb) Copy(cmd,output,OutputState,bb,BackbufferState);
        Plugin::Report({});
    }
    return true;
}
