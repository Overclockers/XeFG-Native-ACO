#pragma once
#include "field_cs.h"
#ifdef FSR_FIELDS_P3
#include "field_clean_cs.h"
#endif

struct Anchor {
    static constexpr UINT slots=
#ifdef FSR_FIELDS_PREVIEW
        12;
    UINT W{},H{};
    bool shift=true;
#else
        3;
    bool shift=!flag("LAB_FIXED_FIELDS");
#endif
    Res middle[3];
#ifdef FIELD_OWNED
    // The replay owns all N-1 destinations in a fenced slot. NGX does not.
    void bindOutputs(unsigned slot, unsigned n, const std::vector<Res>& frames) {
        if (n<3 || n>6 || frames.size()!=n-1 || slot>=slots)
            throw std::runtime_error("invalid output set");
        if (n%2==0) middle[slot]=frames[n/2-1];
        unsigned used=0;
        for (unsigned j=2;j<n;++j)
            if (2*j!=n) later[used++]=frames[j-1];
        while (used<3) later[used++].Reset();
    }
#endif
#if defined(FIELD_BATCH) || defined(FIELD_FUSED)
    Res later[3];
    static constexpr UINT outputs=4;
#else
    static constexpr UINT outputs=1;
#endif
#ifdef FIELD_CLEAN
    static constexpr UINT inputs=8;
#else
    static constexpr UINT inputs=7;
#endif
    static constexpr UINT stride=inputs+outputs;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
#ifdef FSR_FIELDS_P3
    ComPtr<ID3D12PipelineState> hudPipeline;
#endif
    UINT step=0;

    template<class Allocate>
    void init(ID3D12Device* dev, Allocate allocate) {
        for(auto& color:middle) color=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
#if defined(FIELD_BATCH) || (defined(FIELD_FUSED) && !defined(FIELD_OWNED))
        for (auto& color:later) color=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
#endif
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,slots*5*stride,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        HR(dev->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)));
        step=dev->GetDescriptorHandleIncrementSize(desc.Type);
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,inputs,0,0,0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,outputs,0,0,inputs}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable={2,ranges};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants={0,0,4};
#ifdef FIELD_FUSED
        params[1].Constants.Num32BitValues=8;
#endif
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy=1;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        D3D12_ROOT_SIGNATURE_DESC rs{2,params,1,&sampler};
        ComPtr<ID3DBlob> blob,error;
        HR(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));
        HR(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=root.Get();
#ifdef FSR_FIELDS_P3
        ps.CS={field_clean_cs,sizeof field_clean_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&hudPipeline)));
#endif
        ps.CS={field_cs,sizeof field_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)));
#ifndef FSR_FIELDS_PREVIEW
        fprintf(harnessLog,"fields,%u\n",unsigned(shift));
#endif
    }

    template<class DeviceSlot,class FramePair>
    void synth(DeviceSlot& gpu, ID3D12GraphicsCommandList* cmd, FramePair& street, Res* mirror,
               unsigned f,unsigned k,unsigned n,ID3D12Resource* target,ID3D12Resource* clean=nullptr) {
        auto current=street.input[f%2].color.Get();
#ifdef FIELD_OWNED
        if (f && k) return; // All phases were already written, including AMD's midpoint.
#endif
        if (!f || (k+1)*2==n) {
            auto from=f?middle[gpu.slot%3].Get():current;
            State state=f?uav:read;
            bar(cmd,from,state,src);
            bar(cmd,target,uav,dest);
            cmd->CopyResource(target,from);
            bar(cmd,target,dest,uav);
            bar(cmd,from,src,state);
            return;
        }
#if defined(FIELD_BATCH) || defined(FIELD_FUSED)
#ifdef FIELD_BATCH
        if (n!=6) throw std::runtime_error("batch experiment requires 6x");
#endif
        // Compact the phase indices around the native midpoint for even N.
        // Only the offline, single-queue host may reuse this storage across batches.
        if (n<3 || n>6 || k>=n-1) throw std::runtime_error("invalid field phase");
        if (k!=0) {
            const unsigned skip=(n%2==0 && k+1>n/2) ? 1 : 0;
            auto from=later[k-1-skip].Get();
            bar(cmd,from,uav,src);
            bar(cmd,target,uav,dest);
            cmd->CopyResource(target,from);
            bar(cmd,target,dest,uav);
            bar(cmd,from,src,uav);
            return;
        }
#endif
        auto addr=heap->GetCPUDescriptorHandleForHeapStart();
        auto base=heap->GetGPUDescriptorHandleForHeapStart();
        UINT offset=(gpu.slot*5+k)*stride*step;
        addr.ptr+=offset;
        base.ptr+=offset;
        for (auto image:{street.input[(f-1)%2].color.Get(),current,mirror[0].Get(),mirror[1].Get(),
                         mirror[2].Get(),mirror[3].Get()}) {
            gpu.device->CreateShaderResourceView(image,nullptr,addr);
            addr.ptr+=step;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC raw{};
        raw.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        raw.Format=DXGI_FORMAT_R32_TYPELESS;
        raw.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
        raw.Buffer.NumElements=UINT(mirror[4]->GetDesc().Width/4);
        raw.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW;
        gpu.device->CreateShaderResourceView(mirror[4].Get(),&raw,addr);
        addr.ptr+=step;
#ifdef FIELD_CLEAN
        // No HUD-less input means a zero difference and hence no correction.
        gpu.device->CreateShaderResourceView(clean?clean:current,nullptr,addr);
        addr.ptr+=step;
#endif
        gpu.device->CreateUnorderedAccessView(target,nullptr,nullptr,addr);
#if defined(FIELD_BATCH) || defined(FIELD_FUSED)
        for (auto& extra:later) {
            addr.ptr+=step;
            D3D12_UNORDERED_ACCESS_VIEW_DESC nullView{};
            nullView.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
            nullView.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
            gpu.device->CreateUnorderedAccessView(extra.Get(),nullptr,extra?nullptr:&nullView,addr);
        }
#endif
        ID3D12DescriptorHeap* heaps[]={heap.Get()};
        cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRootDescriptorTable(0,base);
        struct Params { UINT w,h; float time; UINT move; };
        Params constants{W,H,float(k+1)/n,UINT(shift)};
        cmd->SetComputeRoot32BitConstants(1,4,&constants,0);
#ifdef FIELD_FUSED
        float times[4]{};
        unsigned used=0;
        for (unsigned j=1;j<n;++j)
            if (2*j!=n) times[used++]=float(j)/n;
        cmd->SetComputeRoot32BitConstants(1,4,times,4);
#endif
#ifdef FSR_FIELDS_P3
        cmd->SetPipelineState(clean?hudPipeline.Get():pipeline.Get());
#else
        cmd->SetPipelineState(pipeline.Get());
#endif
#ifdef FIELD_CLEAN
        if (clean) bar(cmd,clean,dest,read);
#endif
#ifdef FIELD_DIRECT
        bar(cmd,mirror[4].Get(),uav,read);
#endif
#ifdef FIELD_BATCH
        cmd->Dispatch(W/8,H/8,outputs);
#else
        cmd->Dispatch(W/8,H/8,1);
#endif
#ifdef FIELD_CLEAN
        if (clean) bar(cmd,clean,read,dest);
#endif
#ifdef FIELD_DIRECT
        bar(cmd,mirror[4].Get(),read,uav);
#endif
    }
};
