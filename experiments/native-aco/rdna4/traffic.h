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
#ifdef GFX1201_TRAFFIC_TRACE
    ComPtr<ID3D12QueryHeap> stamps;
    Res readback;
    UINT64 rate=0;
    void calibrate(Queue& gpu,const char* point) {
        UINT64 a,b,c,d;
        HR(gpu.queue->GetClockCalibration(&a,&b));
        HR(queue->GetClockCalibration(&c,&d));
        fprintf(harnessLog,"calibration,%s,%llu,%llu,%llu,%llu,%llu\n",point,a,b,c,d,rate);
    }
    void report(unsigned frame) {
        // Called after the existing direct fence, which joins this frame's
        // compute work. The triple-buffered slot has not yet been reused.
        const SIZE_T offset=(frame%3)*chunks*2;
        D3D12_RANGE range{offset*8,(offset+chunks*2)*8};
        UINT64* data=nullptr;
        HR(readback->Map(0,&range,reinterpret_cast<void**>(&data)));
        fprintf(harnessLog,"compute,%u",frame);
        for(unsigned j=0;j<chunks*2;++j) fprintf(harnessLog,",%llu",data[offset+j]);
        fprintf(harnessLog,"\n");
        D3D12_RANGE none{};
        readback->Unmap(0,&none);
    }
#endif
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
        if (chunks<2 || chunks>6 || passes<3 || passes>12 || passes%3)
            throw std::runtime_error("Expected 2x-6x with 3, 6, 9 or 12 async passes");
        // Keep the batch budget and draw traffic fixed across multipliers.
        // Cumulative division preserves the original 4x schedules exactly.
        const unsigned first=passes==12 ? 6 : 3;
        std::array<unsigned,7> ends{};
        fprintf(harnessLog,"schedule,cal");
        for(unsigned j=0;j<chunks;++j) {
            ends[j+1]=first+(passes-first)*j/(chunks-1);
            fprintf(harnessLog,",%u",ends[j+1]-ends[j]);
        }
        fprintf(harnessLog,"\n");
#ifdef GFX1201_TRAFFIC_TRACE
        D3D12_QUERY_HEAP_DESC q{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,6*chunks,0};
        HR(dev->CreateQueryHeap(&q,IID_PPV_ARGS(&stamps)));
        D3D12_RESOURCE_DESC trace{D3D12_RESOURCE_DIMENSION_BUFFER,0,UINT64(6)*chunks*8,
             1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,D3D12_RESOURCE_FLAG_NONE};
        readback=gpu.create(trace,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        HR(queue->GetTimestampFrequency(&rate));
#endif
        for(unsigned i=0;i<commands.size();++i) {
            HR(dev->CreateCommandAllocator(desc.Type,IID_PPV_ARGS(&alloc[i])));
            HR(dev->CreateCommandList(0,desc.Type,alloc[i].Get(),pipeline.Get(),IID_PPV_ARGS(&commands[i])));
            auto cmd=commands[i].Get();
            cmd->SetComputeRootSignature(signature.Get());
            cmd->SetComputeRootUnorderedAccessView(0,scratch->GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER order{};
            order.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV; order.UAV.pResource=scratch.Get();
            const unsigned chunk=i%chunks;
#ifdef GFX1201_TRAFFIC_TRACE
            cmd->EndQuery(stamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2*i);
#endif
            for(unsigned p=ends[chunk];p<ends[chunk+1];++p) {
                cmd->SetComputeRoot32BitConstant(1,p,0);
                cmd->Dispatch(groups,1,1); cmd->ResourceBarrier(1,&order);
            }
#ifdef GFX1201_TRAFFIC_TRACE
            cmd->EndQuery(stamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2*i+1);
            if (chunk+1==chunks) {
                const unsigned base=2*(i-chunk);
                cmd->ResolveQueryData(stamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,base,2*chunks,
                                      readback.Get(),UINT64(base)*8);
            }
#endif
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
