#pragma once
#include "field_cs.h"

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
#ifdef FIELD_BATCH
    Res later[3];
    static constexpr UINT outputs=4;
#else
    static constexpr UINT outputs=1;
#endif
    static constexpr UINT stride=7+outputs;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    UINT step=0;

    template<class Allocate>
    void init(ID3D12Device* dev, Allocate allocate) {
        for(auto& color:middle) color=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
#ifdef FIELD_BATCH
        for (auto& color:later) color=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
#endif
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,slots*5*stride,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        HR(dev->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)));
        step=dev->GetDescriptorHandleIncrementSize(desc.Type);
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,7,0,0,0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,outputs,0,0,7}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable={2,ranges};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants={0,0,4};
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
        ps.CS={field_cs,sizeof field_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)));
#ifndef FSR_FIELDS_PREVIEW
        fprintf(harnessLog,"fields,%u\n",unsigned(shift));
#endif
    }

    template<class DeviceSlot,class FramePair>
    void synth(DeviceSlot& gpu, ID3D12GraphicsCommandList* cmd, FramePair& street, Res* mirror,
               unsigned f,unsigned k,unsigned n,ID3D12Resource* target) {
        auto current=street.input[f%2].color.Get();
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
#ifdef FIELD_BATCH
        if (n!=6) throw std::runtime_error("batch experiment requires 6x");
        if (k!=0) {
            auto from=later[k==1?0:k-2].Get();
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
        gpu.device->CreateUnorderedAccessView(target,nullptr,nullptr,addr);
#ifdef FIELD_BATCH
        for (auto& extra:later) {
            addr.ptr+=step;
            gpu.device->CreateUnorderedAccessView(extra.Get(),nullptr,nullptr,addr);
        }
#endif
        ID3D12DescriptorHeap* heaps[]={heap.Get()};
        cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRootDescriptorTable(0,base);
        struct Params { UINT w,h; float time; UINT move; };
        Params constants{W,H,float(k+1)/n,UINT(shift)};
        cmd->SetComputeRoot32BitConstants(1,4,&constants,0);
        cmd->SetPipelineState(pipeline.Get());
#ifdef FIELD_DIRECT
        bar(cmd,mirror[4].Get(),uav,read);
#endif
        cmd->Dispatch(W/8,H/8,outputs);
#ifdef FIELD_DIRECT
        bar(cmd,mirror[4].Get(),read,uav);
#endif
    }
};
