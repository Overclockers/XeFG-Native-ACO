// Offline probe only. Each mask is emitted by 785 into the unused tail UAV.
// The host fences each phase before mapping. Never export full camera frames.
#pragma once
namespace V2Observe {
inline thread_local std::vector<uint8_t> classes;
inline thread_local ComPtr<ID3D12Resource> camera;
template<class Barrier>
void CopyCamera(ID3D12GraphicsCommandList* list,ID3D12Resource* src,Barrier issue) {
    if (!src) throw std::runtime_error("missing R10 camera");
    const auto desc=src->GetDesc();
    if (desc.Width!=3840 || desc.Height!=2160 || desc.Format!=DXGI_FORMAT_R10G10B10A2_UNORM ||
        desc.MipLevels!=1 || desc.SampleDesc.Count!=1 || desc.DepthOrArraySize!=1)
        throw std::runtime_error("camera layout");
    ComPtr<ID3D12Device> device;
    TensorAudit::Check(src->GetDevice(IID_PPV_ARGS(&device)));
    D3D12_TEXTURE_COPY_LOCATION dst{nullptr,D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    device->GetCopyableFootprints(&desc,0,1,0,&dst.PlacedFootprint,nullptr,nullptr,nullptr);
    if (dst.PlacedFootprint.Footprint.RowPitch!=3840*4) throw std::runtime_error("camera pitch");
    if (!camera) {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC target{D3D12_RESOURCE_DIMENSION_BUFFER,0,3840*2160*4,1,1,1,
            DXGI_FORMAT_UNKNOWN,{1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
        TensorAudit::Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&target,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&camera)));
    }
    dst.pResource=camera.Get();
    D3D12_RESOURCE_BARRIER transition{D3D12_RESOURCE_BARRIER_TYPE_TRANSITION};
    transition.Transition={src,0,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE};
    issue(list,1,&transition);
    D3D12_TEXTURE_COPY_LOCATION from{src,D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    list->CopyTextureRegion(&dst,0,0,0,&from,nullptr);
    std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);
    issue(list,1,&transition);
}
inline bool Enabled(const wchar_t* name) {
    return GetEnvironmentVariableW(name, nullptr, 0)!=0;
}
inline void Votes(int batch,int phase,const UINT* src) {
    UINT hits=0;
    for(UINT y=0;y<1080;y+=8) for(UINT x=0;x<1920;x+=16) {
        const UINT flag=src[4*(y*1920+x)+1];
        for(UINT i=0;i<128;++i) {
            auto p=src+4*((y+i/16)*1920+x+i%16);
            if(p[0]!=0x78ab1234u || p[1]!=flag || flag>1 || p[2]!=i || p[3])
                throw std::runtime_error("inconsistent shortcut votes");
        }
        hits+=flag;
    }
    std::printf("v2votes,%d,%d,%u\n",batch,phase,hits);
}
inline void Print(int batch,int phase,const uint8_t* src) {
    constexpr unsigned W=1920,H=1080;
    auto masks=reinterpret_cast<const UINT*>(src);
    // Each bit describes a whole, reconstructible class. Classes overlap.
    constexpr unsigned N=12;
    constexpr UINT all=(1u<<N)-1;
    struct Counts {
        UINT hit[N]{},mixed[N]{},groups=0;
        void record(UINT both,UINT either) {
            ++groups;
            for (unsigned i=0;i<N;++i) {
                hit[i]+=(both>>i)&1;
                mixed[i]+=((both^either)>>i)&1;
            }
        }
    } pixel,quad,issue,wave,tile;
    UINT comb[8][8]{},hist[16]{},modes[5]{},edges=0;
    for(unsigned y=0;y<H;y+=8) for(unsigned x=0;x<W;x+=16) {
        UINT waveAnd[4]={all,all,all,all},waveOr[4]{},tileAnd=all,tileOr=0;
        for(unsigned k=0;k<4;++k) {
            UINT a[4]={all,all,all,all},o[4]{};
            for(unsigned lane=0;lane<32;++lane) {
                unsigned u=x+lane%16,v=y+k*2+lane/16;
                UINT qAnd=all,qOr=0,mask=0;
                for(unsigned sub=0;sub<4;++sub) {
                    const UINT m=masks[4*(v*W+u)+sub];
                    if ((m&0xffff8000u)!=0x71000000u) throw std::runtime_error("stale capture");
                    const UINT pre=m&7,srv=(m>>3)&7,cam=(m>>6)&255,six=(m>>14)&1;
                    ++comb[pre][srv];
                    const unsigned pos=(2*v+sub/2)*3840+2*u+sub%2;
                    if (classes.size()!=3840*2160 || classes[pos]!=(m&63) ||
                        (pre&~srv) || (six && (srv!=7 || cam!=255)))
                        throw std::runtime_error("inconsistent prequantized or six-colour predicate");
                    UINT f=(pre&1) | ((pre&4)>>1) | (UINT((pre&5)==5)<<2) | (UINT(pre==7)<<3)
                         | ((srv&1)<<4) | ((srv&4)<<3) | (UINT((srv&5)==5)<<6) | (UINT(srv==7)<<7)
                         | (UINT((cam&15)==15)<<8) | (UINT((cam&8)!=0)<<9) | (six<<10)
                         | (UINT((cam&3)==3)<<11);
                    if (u==0 || v==0 || u==W-1 || v==H-1) edges+=six;
                    mask|=((pre>>2)&1)<<sub;
                    pixel.record(f,f);
                    qAnd&=f; qOr|=f;
                    a[sub]&=f; o[sub]|=f;
                }
                ++hist[mask]; quad.record(qAnd,qOr);
                ++modes[(qAnd&256)?4:(qAnd&128)?3:(qAnd&64)?2:(qAnd&32)?1:0];
                tileAnd&=qAnd; tileOr|=qOr;
            }
            for(unsigned sub=0;sub<4;++sub) {
                issue.record(a[sub],o[sub]); waveAnd[sub]&=a[sub]; waveOr[sub]|=o[sub];
            }
        }
        for(unsigned sub=0;sub<4;++sub) wave.record(waveAnd[sub],waveOr[sub]);
        tile.record(tileAnd,tileOr);
    }
    auto emit=[&](const char* kind,const Counts& c) {
        std::printf("v2groups,%d,%d,%s,%u",batch,phase,kind,c.groups);
        for(unsigned i=0;i<N;++i) std::printf(",%u,%u",c.hit[i],c.mixed[i]);
        std::puts("");
    };
    emit("pixel",pixel); emit("quad",quad); emit("issue",issue); emit("wave",wave); emit("tile",tile);
    std::printf("v2masks,%d,%d,%u",batch,phase,edges);
    for(auto n:hist) std::printf(",%u",n);
    for(auto n:modes) std::printf(",%u",n);
    for(auto& row:comb) for(auto n:row) std::printf(",%u",n);
    std::puts("");
    classes.clear();
}
}
