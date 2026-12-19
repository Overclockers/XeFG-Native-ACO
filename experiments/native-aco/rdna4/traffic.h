#include "traffic_cs.h"
struct Traffic {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    std::vector<ComPtr<ID3D12CommandAllocator>> alloc;
    std::vector<ComPtr<ID3D12GraphicsCommandList>> commands;
    unsigned chunks=0;
    Res scratch;
    void init(Queue& gpu,unsigned passes,unsigned parts) {
        chunks=parts;
        alloc.resize(3*chunks);
        commands.resize(3*chunks);
        auto dev=gpu.device.Get();
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
        HR(dev->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)));
        HR(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&ready)));
        HR(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&done)));
        constexpr unsigned groups=32768;
        D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER,0,groups*128*16,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        scratch=gpu.create(buffer,D3D12_HEAP_TYPE_DEFAULT,uav);
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.Num32BitValues=1;
        D3D12_ROOT_SIGNATURE_DESC rs{2,params};
        ComPtr<ID3DBlob> blob;
        HR(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr));
        HR(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&signature)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC cs{};
        cs.pRootSignature=signature.Get(); cs.CS={traffic_cs,sizeof traffic_cs};
        HR(dev->CreateComputePipelineState(&cs,IID_PPV_ARGS(&pipeline)));
        if (chunks!=4 || passes!=12) throw std::runtime_error("Expected a 4x replay with 12 async passes");
        const unsigned ends[]={0,6,8,10,12};
        fprintf(harnessLog,"schedule,cal,6,2,2,2\n");
        for(unsigned i=0;i<commands.size();++i) {
            HR(dev->CreateCommandAllocator(desc.Type,IID_PPV_ARGS(&alloc[i])));
            HR(dev->CreateCommandList(0,desc.Type,alloc[i].Get(),pipeline.Get(),IID_PPV_ARGS(&commands[i])));
            auto cmd=commands[i].Get();
            cmd->SetComputeRootSignature(signature.Get());
            cmd->SetComputeRootUnorderedAccessView(0,scratch->GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER order{};
            order.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV; order.UAV.pResource=scratch.Get();
            const unsigned chunk=i%chunks;
            for(unsigned p=ends[chunk];p<ends[chunk+1];++p) {
                cmd->SetComputeRoot32BitConstant(1,p,0);
                cmd->Dispatch(groups,1,1); cmd->ResourceBarrier(1,&order);
            }
            HR(cmd->Close());
        }
    }
    void begin(Queue& gpu,unsigned f,unsigned chunk) {
        const UINT64 value=UINT64(f)*chunks+chunk+1;
        HR(gpu.queue->Signal(ready.Get(),value));
        HR(queue->Wait(ready.Get(),value));
        ID3D12CommandList* batch[]={commands[gpu.slot*chunks+chunk].Get()};
        queue->ExecuteCommandLists(1,batch);
        HR(queue->Signal(done.Get(),value));
    }
    void join(Queue& gpu,unsigned f) { HR(gpu.queue->Wait(done.Get(),UINT64(f+1)*chunks)); }
};
