#pragma once
// Observe resources while they are still in the provider's
// dispatch scope. The direct experiment retains references for the current pair.
struct ProbeData {
    static constexpr UINT64 pitch=11544; // mlfi_4k_pass190 only
#ifndef FSR_FIELDS_PREVIEW
    static constexpr unsigned frame=65;
    ImageAudit textures,mid;
    Res weights;
#else
    UINT width{},height{};
#endif
#ifdef MLFG_FIELDS
    Res mirror[5];
#endif
    bool captured=false;
#if defined(FIELD_OWNED) || defined(FSR_FIELDS_P3)
    bool omitMidpoint=false;
#endif
    bool reported=false;
#ifndef FSR_FIELDS_PREVIEW
    static void save(ID3D12Resource* r, const std::string& path, UINT64 offset,
                     UINT row, UINT stride, UINT height) {
        std::ofstream file(path+".bin",std::ios::binary);
        file.exceptions(std::ios::badbit|std::ios::failbit);
        BYTE* ptr=nullptr;
        D3D12_RANGE range{offset,offset+UINT64(height-1)*stride+row},none{};
        if (range.End>r->GetDesc().Width) throw std::runtime_error("probe footprint");
        HR(r->Map(0,&range,reinterpret_cast<void**>(&ptr)));
        for (UINT y=0;y<height;y++)
            file.write(reinterpret_cast<const char*>(ptr+offset+UINT64(y)*stride),row);
        r->Unmap(0,&none);
        file.close();
    }
    static void saveImage(ImageAudit& audit,unsigned index,UINT pixel,const char* name) {
        auto& l=audit.layouts.at(index);
        save(audit.buffer.Get(),name,l.Offset,pixel*l.Footprint.Width,l.Footprint.RowPitch,l.Footprint.Height);
    }
    void finish(unsigned f, ImageAudit& audit, unsigned n) {
        if (f==frame-1) saveImage(audit,n-1,4,"previous");
        if (f!=frame) return;
        if (!captured) throw std::runtime_error("MLFI capture not available");
        saveImage(audit,n-1,4,"current");
        saveImage(n==2?audit:mid,0,4,"native");
        saveImage(textures,0,4,"forward");
        saveImage(textures,1,4,"backward");
        saveImage(textures,2,8,"splat0");
        saveImage(textures,3,8,"splat1");
        save(weights.Get(),"weights",pitch+12,W/4*12,UINT(pitch),H/4);
    }
#endif
};

struct ProbeList final : ID3D12GraphicsCommandList {
    ID3D12GraphicsCommandList* cmd;
    ProbeData& data;
    ProbeList(ID3D12GraphicsCommandList* c, ProbeData& d):cmd(c),data(d){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** result) override {
        if (!result) return E_POINTER;
        if (id==__uuidof(IUnknown) || id==__uuidof(ID3D12Object) || id==__uuidof(ID3D12DeviceChild) ||
            id==__uuidof(ID3D12CommandList) || id==__uuidof(ID3D12GraphicsCommandList)) {
            *result=static_cast<ID3D12GraphicsCommandList*>(this);
            AddRef();
            return S_OK;
        }
        return cmd->QueryInterface(id,result);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return cmd->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return cmd->Release(); }
#include "forward_list.h"
    static std::wstring label(ID3D12Object* obj) {
        wchar_t name[256]{};
        UINT bytes=sizeof(name)-sizeof(wchar_t);
        if (!obj || FAILED(obj->GetPrivateData(WKPDID_D3DDebugObjectNameW,&bytes,name))) return {};
        return name;
    }
    ID3D12PipelineState* pso=nullptr;
    unsigned count=0;
    std::map<std::wstring,std::pair<ID3D12Resource*,State>> resources;
    void STDMETHODCALLTYPE SetPipelineState(ID3D12PipelineState* state) override {
        pso=state;
        cmd->SetPipelineState(state);
    }
    void STDMETHODCALLTYPE ResourceBarrier(UINT n,const D3D12_RESOURCE_BARRIER* b) override {
        for (UINT i=0;i<n;i++) {
            bool transition=b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            auto r=transition?b[i].Transition.pResource:b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_UAV?b[i].UAV.pResource:nullptr;
            if (!r) continue;
            auto name=label(r);
            if (name.empty()) continue;
            if (transition) resources[name]={r,b[i].Transition.StateAfter};
            else if (name==L"MLFI_ScratchBuffer") resources[name]={r,uav};
        }
        cmd->ResourceBarrier(n,b);
    }
    void capture() {
#ifdef FSR_FIELDS_PREVIEW
        const UINT W=data.width,H=data.height;
#endif
        if (data.captured || !((W==3840 && H==2160) || (W==2560 && H==1440)))
            throw std::runtime_error("probe profile");
        ComPtr<ID3D12Device> dev;
        HR(cmd->GetDevice(IID_PPV_ARGS(&dev)));
#ifndef MLFG_FIELDS
        auto alloc=[&](UINT64 bytes) {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type=D3D12_HEAP_TYPE_READBACK;
            heap.CreationNodeMask=heap.VisibleNodeMask=1;
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_BUFFER,0,bytes,1,1,1,DXGI_FORMAT_UNKNOWN,
                                  {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
            Res r;
            HR(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,dest,nullptr,IID_PPV_ARGS(&r)));
            return r;
        };
#endif
        std::vector<ID3D12Resource*> images;
        auto add=[&](const wchar_t* name,DXGI_FORMAT fmt) {
            auto [r,state]=resources.at(name);
            auto d=r->GetDesc();
            if (state!=read || d.Format!=fmt || d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                d.MipLevels!=1 || d.DepthOrArraySize!=1 || d.SampleDesc.Count!=1)
                throw std::runtime_error("unexpected MLFI texture");
#ifndef FSR_FIELDS_PREVIEW
            if (!data.reported) fprintf(harnessLog,"field,%ls,%llu,%u,%u\n",name,d.Width,d.Height,UINT(fmt));
#endif
            images.push_back(r);
        };
        add(L"MLFI_PostForwardOF",DXGI_FORMAT_R16G16_FLOAT);
        add(L"MLFI_PostBackwardOF",DXGI_FORMAT_R16G16_FLOAT);
        for (const auto* stem:{L"MLFI_mv_0t05_splatted_packed_",L"MLFI_mv_1tX_splatted_packed_"}) {
            std::wstring chosen;
            for (const auto& [name,item]:resources) {
                if (name.starts_with(stem) && item.second==read) {
                    if (!chosen.empty()) throw std::runtime_error("ambiguous splat history");
                    chosen=name;
                }
            }
            if (chosen.empty()) throw std::runtime_error("no active splat history");
            add(chosen.c_str(),DXGI_FORMAT_R32G32_UINT);
        }
        auto [scratch,state]=resources.at(L"MLFI_ScratchBuffer");
        const UINT64 bytes=(H/4+1)*ProbeData::pitch;
        auto d=scratch->GetDesc();
        if (d.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || d.Width<bytes || state!=uav)
            throw std::runtime_error("unexpected MLFI scratch");
#ifdef FIELD_DIRECT
        // The offline replay serializes all phases on one queue. Hold the
        // provider resources until the next provider call and bind read-only.
        if ((d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)!=0)
            throw std::runtime_error("scratch cannot be read as SRV");
        for (int i=0;i<4;i++) data.mirror[i]=images[i];
        data.mirror[4]=scratch;
#elif defined(MLFG_FIELDS)
        // One queue, snapshots survive through the last generated phase and
        // are reused only by subsequent commands on the same direct queue.
        for (int i=0;i<5;i++) {
            auto from=i==4?scratch:images[i];
            auto before=i==4?uav:read;
            auto desc=from->GetDesc();
            auto& copy=data.mirror[i];
            if (i==4) desc.Width=bytes;
            if (!copy) {
                D3D12_HEAP_PROPERTIES hp{};
                hp.Type=D3D12_HEAP_TYPE_DEFAULT;
                hp.CreationNodeMask=hp.VisibleNodeMask=1;
                desc.Flags=D3D12_RESOURCE_FLAG_NONE;
                HR(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,dest,nullptr,IID_PPV_ARGS(&copy)));
            } else {
                auto prior=copy->GetDesc();
                if (prior.Width!=desc.Width || prior.Height!=desc.Height || prior.Format!=desc.Format)
                    throw std::runtime_error("field size changed");
                bar(cmd,copy.Get(),read,dest);
            }
            bar(cmd,from,before,src);
            if (i==4) cmd->CopyBufferRegion(copy.Get(),0,from,0,bytes);
            else cmd->CopyResource(copy.Get(),from);
            bar(cmd,from,src,before);
            bar(cmd,copy.Get(),dest,read);
        }
#else
        fprintf(harnessLog,"scratch,%llu,%llu\n",d.Width,bytes);
        data.weights=alloc(bytes);
        std::vector<ImageAudit::Image> sources;
        for (auto r:images) sources.push_back({r,read});
        data.textures.copy(dev.Get(),cmd,sources,alloc);
        bar(cmd,scratch,uav,src);
        cmd->CopyBufferRegion(data.weights.Get(),0,scratch,0,bytes);
        bar(cmd,scratch,src,uav);
#endif
        data.captured=true;
        data.reported=true;
    }
    void STDMETHODCALLTYPE Dispatch(UINT x,UINT y,UINT z) override {
        ++count;
        if (label(pso)==L"FFX_MLFI_PASS_190") {
#ifdef FSR_FIELDS_PREVIEW
            try {
                if (x==data.width/8 && y==data.height/8 && z==1) capture();
            } catch (const std::exception& e) {
                data.captured=false;
                Log::Warn("FSR fields capture unavailable: {}",e.what());
            }
#else
            if (!data.reported) fprintf(harnessLog,"synthesis,%u,%u,%u,%u\n",count,x,y,z);
            if (x!=W/8 || y!=H/8 || z!=1) throw std::runtime_error("MLFI dispatch dimensions");
            capture();
#endif
#if defined(FIELD_OWNED) || defined(FSR_FIELDS_P3)
            // A failed capture must still execute the original pass.
            // Keep every other provider dispatch and all resource transitions.
            if (data.captured && data.omitMidpoint) return;
#endif
        }
        cmd->Dispatch(x,y,z);
    }
};
