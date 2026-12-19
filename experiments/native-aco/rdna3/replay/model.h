struct Tokyo {
    Res vertices,indices,bones,textures;
    D3D12_INDEX_BUFFER_VIEW indexView{};
    UINT indexCount, jointCount, animationFrames;
    Tokyo(Queue& gpu,const std::filesystem::path& path,ID3D12DescriptorHeap* heap,UINT step) {
        std::ifstream in(path,std::ios::binary);
        in.exceptions(std::ios::badbit|std::ios::failbit);
        UINT h[8]; in.read(reinterpret_cast<char*>(h),sizeof h);
        if(h[0]!=0x31594b54 || !h[1] || h[1]>4000000 || !h[2] || h[2]>16000000 ||
           !h[3] || h[3]>256 || h[4]!=480 || h[5]!=1024 || h[6]!=11 || h[7]!=4)throw std::runtime_error("invalid Tokyo model");
        indexCount=h[2];jointCount=h[3];animationFrames=h[4];
        auto readBuffer=[&](UINT64 bytes) {
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_BUFFER,0,bytes,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
            auto buf=gpu.create(d,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
            void* ptr; HR(buf->Map(0,nullptr,&ptr));in.read(static_cast<char*>(ptr),bytes);buf->Unmap(0,nullptr);return buf;
        };
        vertices=readBuffer(h[1]*64ull); indices=readBuffer(indexCount*4ull); bones=readBuffer(jointCount*animationFrames*48ull);
        indexView={indices->GetGPUVirtualAddress(),indexCount*4,DXGI_FORMAT_R32_UINT};
        D3D12_RESOURCE_DESC tex{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,h[5],h[5],UINT16(h[7]),UINT16(h[6]),DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN};
        textures=gpu.create(tex,D3D12_HEAP_TYPE_DEFAULT,dest);
        UINT count=h[6]*h[7]; std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(count);
        UINT64 bytes=0; gpu.device->GetCopyableFootprints(&tex,0,count,0,layouts.data(),nullptr,nullptr,&bytes);
        D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_BUFFER,0,bytes,1,1,1,DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
        auto upload=gpu.create(d,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* ptr;HR(upload->Map(0,nullptr,&ptr));
        auto cmd=gpu.open(0);
        for(UINT i=0;i<count;++i){
            auto& fp=layouts[i];
            for(UINT y=0;y<fp.Footprint.Height;++y)
                in.read(static_cast<char*>(ptr)+fp.Offset+SIZE_T(y)*fp.Footprint.RowPitch,fp.Footprint.Width*4);
            D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=upload.Get(); from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;from.PlacedFootprint=fp;
            to.pResource=textures.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;to.SubresourceIndex=i;
            cmd->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        }
        upload->Unmap(0,nullptr);bar(cmd,textures.Get(),dest,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);gpu.submit(0);gpu.drain();
        auto dst=heap->GetCPUDescriptorHandleForHeapStart();dst.ptr+=4*step;
        gpu.device->CreateShaderResourceView(textures.Get(),nullptr,dst);
    }
};
