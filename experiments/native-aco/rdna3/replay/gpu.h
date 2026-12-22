struct Queue {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    unsigned slot=0;
    std::array<ComPtr<ID3D12CommandAllocator>,24> alloc;
    std::array<ComPtr<ID3D12GraphicsCommandList>,24> lists;
    UINT64 value=0;
    HANDLE event=nullptr;

    Queue() {
        ComPtr<IDXGIFactory4> factory;
        HR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i=0;;++i) {
            HR(factory->EnumAdapters1(i,&adapter));
            DXGI_ADAPTER_DESC1 desc;
            HR(adapter->GetDesc1(&desc));
            bool match=desc.VendorId==0x1002 && desc.DeviceId==settingU("TEST_PCI",0x744c);
#ifdef MIDPOINT_REPLAY
            // The OptiScaler integration test pairs runs on the same physical
            // adapter, even when DXGI reports a different vendor to the host.
            if (auto expected=getenv("LAB_OPTI_LUID")) {
                char luid[24]{};
                snprintf(luid,sizeof(luid),"%08x:%08x",unsigned(desc.AdapterLuid.HighPart),desc.AdapterLuid.LowPart);
                match=std::string(expected)==luid;
            }
#endif
            if (match) {
                fprintf(harnessLog,"adapter=%04x:%04x luid=%08x:%08x\n",desc.VendorId,desc.DeviceId,
                       desc.AdapterLuid.HighPart,desc.AdapterLuid.LowPart);
                break;
            }
            adapter.Reset();
        }
        HR(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device)));
        D3D12_COMMAND_QUEUE_DESC desc{};
        HR(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)));
        HR(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
        event=CreateEvent(nullptr,FALSE,FALSE,nullptr);
        if (!event) throw std::runtime_error("CreateEvent");
        for (unsigned i=0;i<lists.size();++i) {
            HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc[i])));
            HR(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc[i].Get(),nullptr,IID_PPV_ARGS(&lists[i])));
            HR(lists[i]->Close());
        }
    }
    ~Queue() { if (event) CloseHandle(event); }
    ID3D12GraphicsCommandList* open(unsigned i) {
        i+=8*slot;
        HR(alloc[i]->Reset());
        HR(lists[i]->Reset(alloc[i].Get(),nullptr));
        return lists[i].Get();
    }
    void submit(unsigned i) {
        i+=8*slot;
        HR(lists[i]->Close());
        ID3D12CommandList* items[]={lists[i].Get()};
        queue->ExecuteCommandLists(1,items);
    }
    void drain() {
        HR(queue->Signal(fence.Get(),++value));
        HR(fence->SetEventOnCompletion(value,event));
        if (WaitForSingleObject(event,60000)!=WAIT_OBJECT_0) throw std::runtime_error("queue timeout");
        HR(device->GetDeviceRemovedReason());
    }
    Res create(const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE type, State state) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=type;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        Res result;
        HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&result)));
        return result;
    }
};
