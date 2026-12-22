// Experimental off-centre synthesis from the 4.0.2 fields. UV displacements.
Texture2D<float4> prevFrame : register(t0);
Texture2D<float4> nextFrame : register(t1);
Texture2D<float2> prevFlow : register(t2);
Texture2D<float2> nextFlow : register(t3);
Texture2D<uint2> prevGame : register(t4);
Texture2D<uint2> nextGame : register(t5);
ByteAddressBuffer masks : register(t6);
RWTexture2D<float4> result : register(u0);
SamplerState clampLinear : register(s0);
cbuffer View : register(b0) { uint2 extent; float phase; uint shiftFields; };
#ifdef FIELD_BATCH
RWTexture2D<float4> later1 : register(u1);
RWTexture2D<float4> later2 : register(u2);
RWTexture2D<float4> later3 : register(u3);
#endif

struct Mixture { float4 moving; float fixedWeight; };
Mixture weightsAt(uint2 p) {
    uint3 packed=masks.Load3(11544*(1+p.y)+12*(1+p.x));
    Mixture c;
    c.moving=f16tof32(uint4(packed.x,packed.x>>16,packed.y,packed.y>>16)&65535);
    c.fixedWeight=f16tof32(packed.z&65535);
    return c;
}
Mixture combine(Mixture a,Mixture b,float fraction) {
    Mixture c;
    c.moving=lerp(a.moving,b.moving,fraction);
    c.fixedWeight=lerp(a.fixedWeight,b.fixedWeight,fraction);
    return c;
}
Mixture weights(float2 q) {
    uint2 hi=extent/4-1;
    float2 grid=clamp(q*extent*.25-.5,0,float2(hi));
    uint2 lo=uint2(grid),up=min(lo+1,hi);
    float2 f=frac(grid);
    return combine(combine(weightsAt(lo),weightsAt(uint2(up.x,lo.y)),f.x),
                   combine(weightsAt(uint2(lo.x,up.y)),weightsAt(up),f.x),f.y);
}
float2 displacement(Texture2D<uint2> field,float2 q,out float confidence) {
    uint w,h;
    field.GetDimensions(w,h);
    uint2 size=uint2(w,h);
    uint2 cell=uint2(clamp((q-.5/extent)*size,0,float2(size-1)));
    uint packed=field.Load(int3(cell,0)).x;
    uint4 xy=field.GatherRed(clampLinear,q);
    uint4 priority=field.GatherGreen(clampLinear,q);
    float4 ok=float4(xy!=0x7bff7bffu)*float4(priority!=0);
    float2 f=frac(q*size-.5);
    confidence=lerp(lerp(ok.w,ok.z,f.x),lerp(ok.x,ok.y,f.x),f.y);
    float2 d=f16tof32(uint2(packed&65535,packed>>16));
    return d.x==65504 || !all(isfinite(d)) ? 0 : d;
}
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (any(id.xy>=extent)) return;
    float t=phase;
#ifdef FIELD_BATCH
    t=id.z==0?1.0/6.0:id.z==1?2.0/6.0:id.z==2?4.0/6.0:5.0/6.0;
#endif
    float2 uv=(float2(id.xy)+.5)/extent;
    float2 mid=uv;
    if (shiftFields) {
        float2 velocity=nextFlow.SampleLevel(clampLinear,uv,0)-prevFlow.SampleLevel(clampLinear,uv,0);
        mid=saturate(uv+(.5-t)*velocity);
    }
    float left=2*t, right=2*(1-t);
    float validA,validB;
    float2 a=displacement(prevGame,mid,validA);
    float2 b=displacement(nextGame,mid,validB);
    float3 ga=prevFrame.SampleLevel(clampLinear,uv-left*a,0).rgb;
    float3 gb=nextFrame.SampleLevel(clampLinear,uv-right*b,0).rgb;
    float2 oa=prevFlow.SampleLevel(clampLinear,mid,0);
    float2 ob=nextFlow.SampleLevel(clampLinear,mid,0);
    float3 fa=prevFrame.SampleLevel(clampLinear,uv+left*oa,0).rgb;
    float3 fb=nextFrame.SampleLevel(clampLinear,uv+right*ob,0).rgb;
    float3 raw=lerp(prevFrame.Load(int3(id.xy,0)).rgb,nextFrame.Load(int3(id.xy,0)).rgb,t);
    Mixture m=weights(mid);
    float4 w=m.moving*float4(left,right,right,left);
#ifdef FIELD_VISIBILITY
    // When the endpoint projections disagree, attenuate the more distant
    // endpoint only in proportion to trajectory inconsistency and color error.
    float2 disagreement=(a+b)*extent;
    float3 delta=abs(ga-gb);
    float contrast=smoothstep(.035,.20,max(delta.x,max(delta.y,delta.z)));
    float risk=max(1-min(validA,validB),smoothstep(.5,5,length(disagreement)))*contrast;
    float nearBias=risk*abs(2*t-1);
    w*=lerp(1,t<.5?float4(.2,1,1,.2):float4(1,.2,.2,1),nearBias);
#endif
    float3 color=w.x*lerp(ga,gb,validB)+w.y*lerp(gb,ga,validA)+w.z*fa+w.w*fb+m.fixedWeight*raw;
    float4 value=float4(color/max(dot(w,1)+m.fixedWeight,1e-6),1);
#ifdef FIELD_BATCH
    if (id.z==1) later1[id.xy]=value;
    else if (id.z==2) later2[id.xy]=value;
    else if (id.z==3) later3[id.xy]=value;
    else result[id.xy]=value;
#else
    result[id.xy]=value;
#endif
}
