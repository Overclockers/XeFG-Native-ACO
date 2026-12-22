#pragma once
#include "mesh_vs.h"
#include "mesh_ps.h"
#include "screen_vs.h"
#include "post_ps.h"

struct Vec4 { float x,y,z,w; };
#include "model.h"
struct View { Vec4 cam,prev,timing; UINT base,sphere,taps,pad; Vec4 dims; };
constexpr unsigned period=480;
inline float angle(unsigned f) { return (f%period)*(6.28318530718f/period); }
inline Vec4 camera(float t,bool moving) {
#ifdef GFX1201_REPLAY
    static const std::string scene = getenv("GFX12_SCENE") ? getenv("GFX12_SCENE") : "walk";
#ifdef MIDPOINT_REPLAY
    // The scored span is frames 64-71. Keep yaw linear through it, including
    // the independent subframe renders in scoreMidpoints.
    if(scene=="yaw" || scene=="fastyaw")
        return {2.f,6.f,-8.f,(t*(period/6.28318530718f)-67.f)*(scene=="yaw"?.0125f:.0375f)};
#endif
    if(scene=="pan") return {5.0f*sinf(t),4.0f,-13.25f,0};
    if(scene=="canopy") return {2.0f,6.0f,-8.0f,.8f*sinf(5*t)};
    if(scene=="traverse") {
        // Pass near the shop fronts. A short pan around the midpoint is
        // continuous across frames, including the 479 -> 0 wrap.
        float orbit=.28f+.62f*sinf(t), radius=10.75f+1.3f*cosf(t);
        float pan=.32f*sinf(7*t)*expf(-9.f*(1.f+cosf(t)));
        return {radius*sinf(orbit),2.55f+.16f*sinf(2*t),-radius*cosf(orbit),-orbit+pan};
    }
#endif
    float orbit=moving ? .30f+.62f*sinf(t) : .36f;
    float radius=moving ? 13.25f+1.6f*cosf(t) : 13.25f;
    static const bool close=_wgetenv(L"R578_CLOSE")!=nullptr;
    if(close)radius=9.1f+.38f*cosf(t);
    return {radius*sinf(orbit),(close ? 2.85f : 4.65f)+.16f*(moving?sinf(t):0.f),-radius*cosf(orbit),-orbit};
}
inline View makeView(unsigned f,bool moving,unsigned taps) {
    float t=angle(f),prev=angle((f+period-1)%period);
    constexpr float jx[]={-.1875f,.3125f,-.3125f,.1875f,-.0625f,.4375f,-.46875f,.03125f};
    constexpr float jy[]={-.12962961f,.20370370f,-.35185185f,-.01851850f,.31481487f,-.24074072f,.42592597f,.09259260f};
    return {camera(t,moving),camera(prev,moving),{t,prev,jx[f%8],jy[f%8]},0,0,taps,0,{float(RW),float(RH),float(W),float(H)}};
}
struct Street {
    struct Frame { Res color,depth,motion,clean; };
    std::array<Frame,2> input;
    Res albedo,zbuffer;
    std::unique_ptr<Tokyo> model;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> mesh,post;
    ComPtr<ID3D12DescriptorHeap> rtv,dsv,srv;
    UINT rtStep,svStep;
    static constexpr State pixel=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static D3D12_CPU_DESCRIPTOR_HANDLE cpu(ID3D12DescriptorHeap* heap,UINT index,UINT step) {
        auto h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=SIZE_T(index)*step; return h;
    }
    Street(Queue& gpu,const std::filesystem::path& modelFile) {
        auto dev=gpu.device.Get();
        auto tex=[&](UINT w,UINT h,DXGI_FORMAT fmt,State state,D3D12_RESOURCE_FLAGS flags) {
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,w,h,1,1,fmt,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,flags};
            return gpu.create(d,D3D12_HEAP_TYPE_DEFAULT,state);
        };
        auto heap=[&](D3D12_DESCRIPTOR_HEAP_TYPE type,UINT n,bool visible,auto& ptr) {
            D3D12_DESCRIPTOR_HEAP_DESC d{type,n,visible?D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE:D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
            HR(dev->CreateDescriptorHeap(&d,IID_PPV_ARGS(&ptr)));
        };
        heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV,10,false,rtv); heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,false,dsv);
        heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,5,true,srv);
        rtStep=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        svStep=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        albedo=tex(RW,RH,cf,pixel,flags);
        zbuffer=tex(padded?(RW+3)&~3u:RW,padded?(RH+3)&~3u:RH,padded?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_D32_FLOAT,padded?dest:D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        D3D12_DEPTH_STENCIL_VIEW_DESC zview{}; zview.Format=padded?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_D32_FLOAT; zview.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D; dev->CreateDepthStencilView(zbuffer.Get(),&zview,dsv->GetCPUDescriptorHandleForHeapStart());
        for(UINT i=0;i<2;i++) {
            auto& f=input[i];
            f.color=tex(W,H,cf,read,flags); f.depth=tex(RW,RH,DXGI_FORMAT_R32_FLOAT,dest,flags);
            f.motion=tex(RW,RH,DXGI_FORMAT_R16G16_FLOAT,dest,flags);
            if(hud){f.clean=tex(W,H,cf,dest,flags);dev->CreateRenderTargetView(f.clean.Get(),nullptr,cpu(rtv.Get(),8+i,rtStep));}
            UINT j=4*i;
            for(auto res:{albedo.Get(),f.depth.Get(),f.motion.Get(),f.color.Get()})
                dev->CreateRenderTargetView(res,nullptr,cpu(rtv.Get(),j++,rtStep));
            dev->CreateShaderResourceView(albedo.Get(),nullptr,cpu(srv.Get(),2*i,svStep));
            dev->CreateShaderResourceView(f.depth.Get(),nullptr,cpu(srv.Get(),2*i+1,svStep));
        }
        model=std::make_unique<Tokyo>(gpu,modelFile,srv.Get(),svStep);
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,1,0,0};
        D3D12_ROOT_PARAMETER params[5]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; params[0].Constants.Num32BitValues=sizeof(View)/4;
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; params[2].DescriptorTable={1,&range}; params[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; params[3].Descriptor.ShaderRegister=3; params[3].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        D3D12_DESCRIPTOR_RANGE atlas{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,4,0,0};
        params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[4].DescriptorTable={1,&atlas};params[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC samp{}; samp.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU=samp.AddressV=samp.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP; samp.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS; samp.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        samp.MaxLOD=D3D12_FLOAT32_MAX;
        D3D12_STATIC_SAMPLER_DESC samplers[]={samp,samp};samplers[1].ShaderRegister=1;samplers[1].AddressU=samplers[1].AddressV=D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        D3D12_ROOT_SIGNATURE_DESC rs{5,params,2,samplers}; ComPtr<ID3DBlob> blob;
        HR(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr));
        HR(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature=root.Get(); pd.VS={mesh_vs,sizeof mesh_vs}; pd.PS={mesh_ps,sizeof mesh_ps};
        pd.SampleMask=UINT_MAX; pd.SampleDesc.Count=1; pd.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE; pd.RasterizerState.DepthClipEnable=TRUE;
        pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.NumRenderTargets=3; pd.RTVFormats[0]=cf; pd.RTVFormats[1]=DXGI_FORMAT_R32_FLOAT; pd.RTVFormats[2]=DXGI_FORMAT_R16G16_FLOAT;
        pd.DSVFormat=zview.Format; pd.DepthStencilState.DepthEnable=TRUE;
        pd.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL; pd.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_GREATER;
        HR(dev->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&mesh)));
        pd.VS={screen_vs,sizeof screen_vs}; pd.PS={post_ps,sizeof post_ps};
        pd.NumRenderTargets=1; pd.RTVFormats[1]=pd.RTVFormats[2]=pd.DSVFormat=DXGI_FORMAT_UNKNOWN;
        pd.DepthStencilState.DepthEnable=FALSE;
        HR(dev->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&post)));
    }
    void draw(ID3D12GraphicsCommandList* cmd,unsigned frame,View view,unsigned animationStep=1) {
        unsigned i=frame%2; auto& f=input[i];
        auto target=cpu(rtv.Get(),4*i,rtStep),depth=dsv->GetCPUDescriptorHandleForHeapStart();
        bar(cmd,albedo.Get(),pixel,rt); bar(cmd,f.color.Get(),read,rt);
        bar(cmd,f.depth.Get(),dest,rt); bar(cmd,f.motion.Get(),dest,rt);
        const float zero[4]{};
        for(UINT k=0;k<3;k++) cmd->ClearRenderTargetView(cpu(rtv.Get(),4*i+k,rtStep),zero,0,nullptr);
        if(forwardZ){const float one[4]{1,1,1,1};cmd->ClearRenderTargetView(cpu(rtv.Get(),4*i+1,rtStep),one,0,nullptr);}
        if(padded)bar(cmd,zbuffer.Get(),dest,D3D12_RESOURCE_STATE_DEPTH_WRITE);cmd->ClearDepthStencilView(depth,padded?(D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL):D3D12_CLEAR_FLAG_DEPTH,0,0,0,nullptr);
        auto viewport=[&](UINT w,UINT h) {
            D3D12_VIEWPORT vp{0,0,float(w),float(h),0,1}; D3D12_RECT rect{0,0,LONG(w),LONG(h)};
            cmd->RSSetViewports(1,&vp); cmd->RSSetScissorRects(1,&rect);
        };
        viewport(RW,RH); ID3D12DescriptorHeap* heaps[]={srv.Get()}; cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetGraphicsRootSignature(root.Get()); cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->SetGraphicsRootShaderResourceView(1,model->vertices->GetGPUVirtualAddress());
        cmd->OMSetRenderTargets(3,&target,TRUE,&depth); cmd->SetPipelineState(mesh.Get());
        auto atlas=srv->GetGPUDescriptorHandleForHeapStart();atlas.ptr+=4*svStep;
        cmd->SetGraphicsRootDescriptorTable(4,atlas);
        cmd->SetGraphicsRootShaderResourceView(3,model->bones->GetGPUVirtualAddress());
        view.base=(frame*animationStep%model->animationFrames)*model->jointCount;
        view.sphere=((frame*animationStep+model->animationFrames-animationStep)%model->animationFrames)*model->jointCount;
        cmd->SetGraphicsRoot32BitConstants(0,sizeof(View)/4,&view,0);
        cmd->IASetIndexBuffer(&model->indexView);cmd->DrawIndexedInstanced(model->indexCount,1,0,0,0);
        bar(cmd,albedo.Get(),rt,pixel); bar(cmd,f.depth.Get(),rt,pixel); bar(cmd,f.motion.Get(),rt,dest);
        target=cpu(rtv.Get(),4*i+3,rtStep); cmd->OMSetRenderTargets(1,&target,TRUE,nullptr); viewport(W,H);
        auto table=srv->GetGPUDescriptorHandleForHeapStart(); table.ptr+=UINT64(2*i)*svStep;
        cmd->SetGraphicsRootDescriptorTable(2,table); cmd->SetPipelineState(post.Get()); cmd->DrawInstanced(3,1,0,0);
        if(hud){
            bar(cmd,f.clean.Get(),dest,rt);
            target=cpu(rtv.Get(),8+i,rtStep);cmd->OMSetRenderTargets(1,&target,TRUE,nullptr);
            cmd->SetGraphicsRoot32BitConstant(0,view.pad|2,15);cmd->DrawInstanced(3,1,0,0);
            bar(cmd,f.clean.Get(),rt,dest);
        }
        if(padded)bar(cmd,zbuffer.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,dest);bar(cmd,f.depth.Get(),pixel,dest); bar(cmd,f.color.Get(),rt,read);
    }
};
