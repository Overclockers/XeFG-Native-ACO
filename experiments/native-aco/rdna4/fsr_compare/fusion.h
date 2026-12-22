#pragma once
#include "fusion_clear.h"
#include "fusion_project.h"
#include "fusion_cs.h"

// Only the direct queue accesses the shared projection field. A slot's
// descriptor slices and midpoint images survive until its fence completes.
struct Anchor {
    Res middle[3], amd[3], field;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> clear, project, compose;
    UINT step{};
    static constexpr unsigned descriptors=8;

    template<class Allocate>
    void init(ID3D12Device* dev, Allocate allocate) {
        for(auto& image:middle) image=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (DUAL_MID) for(auto& image:amd) image=allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,3*5*descriptors,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        HR(dev->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)));
        step=dev->GetDescriptorHandleIncrementSize(desc.Type);
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,6,0,0,0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,2,0,0,6}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable={2,ranges};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants={0,0,10};
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy=1;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        D3D12_ROOT_SIGNATURE_DESC rs{2,params,1,&sampler};
        ComPtr<ID3DBlob> blob,error;
        HR(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));
        HR(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
        auto create=[&](const auto& shader,auto& pipeline) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
            ps.pRootSignature=root.Get();
            ps.CS={shader,sizeof shader};
            HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)));
        };
        create(fusion_clear,clear);
        create(fusion_project,project);
        create(fusion_cs,compose);
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd{D3D12_RESOURCE_DIMENSION_BUFFER,0,UINT64(8)*RW*RH,1,1,1,DXGI_FORMAT_UNKNOWN,
                                {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        HR(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,uav,nullptr,IID_PPV_ARGS(&field)));
    }

    void synth(Queue& gpu, ID3D12GraphicsCommandList* cmd, Street& street, const View& v,
               unsigned f,unsigned k,unsigned n,ID3D12Resource* target) {
        auto& in=street.input[f%2];
        if (!f) {
            bar(cmd,in.color.Get(),read,src);
            bar(cmd,target,uav,dest);
            cmd->CopyResource(target,in.color.Get());
            bar(cmd,target,dest,uav);
            bar(cmd,in.color.Get(),src,read);
            return;
        }
        auto mid=middle[gpu.slot].Get();
        auto second=DUAL_MID?amd[gpu.slot].Get():mid;
        auto addr=heap->GetCPUDescriptorHandleForHeapStart();
        auto base=heap->GetGPUDescriptorHandleForHeapStart();
        auto offset=(gpu.slot*5+k)*descriptors*step;
        addr.ptr+=offset;
        base.ptr+=offset;
        for (auto image:{street.input[(f-1)%2].color.Get(),in.color.Get(),mid,in.motion.Get(),in.depth.Get(),second}) {
            gpu.device->CreateShaderResourceView(image,nullptr,addr);
            addr.ptr+=step;
        }
        gpu.device->CreateUnorderedAccessView(target,nullptr,nullptr,addr);
        addr.ptr+=step;
        D3D12_UNORDERED_ACCESS_VIEW_DESC raw{};
        raw.Format=DXGI_FORMAT_R32_TYPELESS;
        raw.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
        raw.Buffer.NumElements=2*RW*RH;
        raw.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
        gpu.device->CreateUnorderedAccessView(field.Get(),nullptr,&raw,addr);
        bar(cmd,mid,uav,read);
        if (DUAL_MID) bar(cmd,second,uav,read);
        bar(cmd,in.motion.Get(),dest,read);
        bar(cmd,in.depth.Get(),dest,read);
        ID3D12DescriptorHeap* heaps[]={heap.Get()};
        cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRootDescriptorTable(0,base);
        const float t=float(k+1)/n;
        struct FieldParams { UINT w,h,x,y; float sx,sy; int offsets[4]; };
        FieldParams fieldParams{RW,RH,RW,RH,RW*(1-t),RH*(1-t),{}};
        cmd->SetComputeRoot32BitConstants(1,10,&fieldParams,0);
        D3D12_RESOURCE_BARRIER sync{};
        sync.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        sync.UAV.pResource=field.Get();
        for (auto kernel:{clear.Get(),project.Get()}) {
            cmd->SetPipelineState(kernel);
            cmd->Dispatch((RW+7)/8,(RH+7)/8,1);
            cmd->ResourceBarrier(1,&sync);
        }
        struct ColorParams { UINT w,h,x,y; float jx,jy,time,pad; };
        ColorParams colorParams{RW,RH,W,H,v.timing.z,v.timing.w,t,0};
        cmd->SetComputeRoot32BitConstants(1,8,&colorParams,0);
        cmd->SetPipelineState(compose.Get());
        cmd->Dispatch((W+7)/8,(H+7)/8,1);
        cmd->ResourceBarrier(1,&sync);
        bar(cmd,in.depth.Get(),read,dest);
        bar(cmd,in.motion.Get(),read,dest);
        if (DUAL_MID) bar(cmd,second,read,uav);
        bar(cmd,mid,read,uav);
    }
};
