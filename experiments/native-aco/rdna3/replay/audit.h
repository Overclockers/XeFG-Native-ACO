struct ImageAudit {
    struct Image { ID3D12Resource* texture; State state; };
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts;
    Res buffer;

    template<class Allocate>
    void copy(ID3D12Device* device, ID3D12GraphicsCommandList* list, const std::vector<Image>& images, Allocate allocate) {
        layouts.resize(images.size());
        UINT64 end = 0;
        for (size_t i = 0; i < images.size(); ++i) {
            auto desc = images[i].texture->GetDesc();
            UINT64 start = (end + 511) & ~UINT64(511);
            device->GetCopyableFootprints(&desc, 0, 1, start, &layouts[i], nullptr, nullptr, nullptr);
            end = layouts[i].Offset + UINT64(layouts[i].Footprint.RowPitch) * desc.Height;
        }
        if (!buffer || buffer->GetDesc().Width < end) buffer = allocate(end);
        for (size_t i = 0; i < images.size(); ++i) {
            const auto& image = images[i];
            D3D12_TEXTURE_COPY_LOCATION to{}, from{};
            to.pResource = buffer.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = layouts[i];
            from.pResource = image.texture;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            bar(list, image.texture, image.state, src);
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            bar(list, image.texture, src, image.state);
        }
    }

    void report(unsigned f, unsigned outputCount) {
        BYTE* data;
        HR(buffer->Map(0, nullptr, reinterpret_cast<void**>(&data)));
        auto row = [&](size_t i, unsigned y) {
            return reinterpret_cast<const uint32_t*>(data + layouts[i].Offset + size_t(y)*layouts[i].Footprint.RowPitch);
        };
        for (size_t i = 0; i < layouts.size(); ++i) {
            BCRYPT_HASH_HANDLE hash{};
            if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)) throw std::runtime_error("SHA-256 readback failed");
            auto& shape = layouts[i].Footprint;
            for (unsigned y = 0; y < shape.Height; ++y) {
                auto pixels = reinterpret_cast<BYTE*>(const_cast<uint32_t*>(row(i,y)));
                if (BCryptHashData(hash, pixels, shape.Width*4, 0)) throw std::runtime_error("SHA-256 readback failed");
            }
            BYTE digest[32]{};
            if (BCryptFinishHash(hash, digest, sizeof(digest), 0)) throw std::runtime_error("SHA-256 readback failed");
            BCryptDestroyHash(hash);
            fprintf(harnessLog,"%s,%u,%zu,", i<outputCount ? "pix" : "input", f, i<outputCount ? i : i-outputCount);
            for (auto b : digest) fprintf(harnessLog,"%02x", b);
            fprintf(harnessLog,"%s\n","");
        }
        D3D12_RANGE noWrites{0,0};
        buffer->Unmap(0,&noWrites);
    }
};
