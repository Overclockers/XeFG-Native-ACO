#pragma once
#include "anchor_cs.h"
#if SPLAT
#include "clear_cs.h"
#include "project_cs.h"
#endif

// A private per-slot midpoint, consumed on the direct queue. Never touch future caller outputs.
struct Anchor {
    Res middle[3];
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
#if SPLAT
    Res field;
    ComPtr<ID3D12PipelineState> clear,project;
#endif
    static constexpr UINT descriptors=6+SPLAT;
    UINT step{};

    template<class Allocate>
    void init(ID3D12Device* dev, Allocate allocate) {
        for (auto& image : middle) image = allocate(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,3*5*descriptors,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        HR(dev->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)));
        step = dev->GetDescriptorHandleIncrementSize(desc.Type);
        D3D12_DESCRIPTOR_RANGE ranges[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,0,0,0},
                                            {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1+SPLAT,0,0,5}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable = {2,ranges};
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants = {0,0,5};
        D3D12_STATIC_SAMPLER_DESC samplers[2]{};
        for (UINT i=0;i<2;++i) {
            auto& s = samplers[i];
            s.ShaderRegister=i;
            s.Filter=i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            s.AddressU=s.AddressV=s.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.MaxAnisotropy=1;
            s.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        }
        D3D12_ROOT_SIGNATURE_DESC rs{2,params,2,samplers};
        ComPtr<ID3DBlob> blob,error;
        HR(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error));
        HR(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=root.Get();
        ps.CS={anchor_cs,sizeof anchor_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pso)));
#if SPLAT
        if (uint64_t(RW)*RH > (1u<<22)) throw std::runtime_error("Splat source index overflow");
        ps.CS={clear_cs,sizeof clear_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&clear)));
        ps.CS={project_cs,sizeof project_cs};
        HR(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&project)));
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,RW,RH,1,1,DXGI_FORMAT_R32_UINT,
                                {1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        HR(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,uav,nullptr,IID_PPV_ARGS(&field)));
#endif
    }

    void synth(Queue& gpu, ID3D12GraphicsCommandList* cmd, Street& street, const View& v,
               unsigned f, unsigned k, unsigned n, ID3D12Resource* target) {
        auto& in=street.input[f%2];
        auto mid=middle[gpu.slot].Get();
        if (f==0 || 2*(k+1)==n) {
            auto from=f ? mid : in.color.Get();
            auto state=f ? uav : read;
            bar(cmd,from,state,src);
            bar(cmd,target,uav,dest);
            cmd->CopyResource(target,from);
            bar(cmd,target,dest,uav);
            bar(cmd,from,src,state);
            return;
        }
        auto addr=heap->GetCPUDescriptorHandleForHeapStart();
        auto base=heap->GetGPUDescriptorHandleForHeapStart();
        auto offset=(gpu.slot*5+k)*descriptors*step;
        addr.ptr+=offset;
        base.ptr+=offset;
        for (auto image : {street.input[(f-1)%2].color.Get(),in.color.Get(),mid,in.motion.Get(),in.depth.Get()}) {
            gpu.device->CreateShaderResourceView(image,nullptr,addr);
            addr.ptr+=step;
        }
        gpu.device->CreateUnorderedAccessView(target,nullptr,nullptr,addr);
#if SPLAT
        addr.ptr+=step;
        gpu.device->CreateUnorderedAccessView(field.Get(),nullptr,nullptr,addr);
#endif
        bar(cmd,mid,uav,read);
        bar(cmd,in.motion.Get(),dest,read);
#if REFINE || SPLAT
        bar(cmd,in.depth.Get(),dest,read);
#endif
        ID3D12DescriptorHeap* heaps[]={heap.Get()};
        cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetPipelineState(pso.Get());
        cmd->SetComputeRootDescriptorTable(0,base);
        float values[]={1.f/W,1.f/H,v.timing.z/RW,v.timing.w/RH,float(k+1)/n};
        cmd->SetComputeRoot32BitConstants(1,5,values,0);
#if SPLAT
        D3D12_RESOURCE_BARRIER sync{};
        sync.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        sync.UAV.pResource=field.Get();
        for (auto kernel : {clear.Get(),project.Get()}) {
            cmd->SetPipelineState(kernel);
            cmd->Dispatch((RW+7)/8,(RH+7)/8,1);
            cmd->ResourceBarrier(1,&sync);
        }
        cmd->SetPipelineState(pso.Get());
#endif
        cmd->Dispatch((W+7)/8,(H+7)/8,1);
#if SPLAT
        cmd->ResourceBarrier(1,&sync);
#endif
        bar(cmd,in.motion.Get(),read,dest);
#if REFINE || SPLAT
        bar(cmd,in.depth.Get(),read,dest);
#endif
        bar(cmd,mid,read,uav);
    }
};
