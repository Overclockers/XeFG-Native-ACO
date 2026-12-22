// The original padded XeFG pass produces two planes of half displacements
// from the current frame towards t. Coordinates are on the jittered input grid.
Texture2D<float4> oldColor : register(t0);
Texture2D<float4> newColor : register(t1);
Texture2D<float4> primary : register(t2);
Texture2D<float2> motion : register(t3);
Texture2D<float> depth : register(t4);
Texture2D<float4> secondary : register(t5);
SamplerState bilinear : register(s0);
RWTexture2D<float4> outputColor : register(u0);
RWByteAddressBuffer field : register(u1);
cbuffer Params : register(b0) {
    uint2 renderSize;
    uint2 displaySize;
    float2 jitter;
    float time;
    float unused;
};

[numthreads(8,8,1)]
void clearField(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= renderSize)) return;
    uint offset = id.y * renderSize.x + id.x;
    field.Store(offset*4,0);
    field.Store((offset + renderSize.x*renderSize.y)*4,0);
}

float errorRGB(float3 x, float3 y) {
    float3 d = abs(x-y);
    return max(d.x,max(d.y,d.z));
}

bool inside(float2 v) {
    return all(v>=0) && all(v<=1);
}

[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= displaySize)) return;
    float2 uv = (float2(id.xy)+.5)/displaySize;
    int2 cell = clamp(int2(floor(uv*renderSize+jitter)),0,int2(renderSize)-1);
    uint pos = cell.y*renderSize.x+cell.x;
    uint2 packed = uint2(field.Load(4*pos),field.Load(4*(pos+renderSize.x*renderSize.y)));
    bool valid = all((packed & 0x80000000u)!=0);
    float2 v = f16tof32(packed & 65535u)/(float2(renderSize)*(1-time));
    if (!valid) v=motion.Load(int3(cell,0));
    float2 uvNew = uv - (1-time)*v;
    int2 hit = clamp(int2(floor(uvNew*renderSize+jitter)),0,int2(renderSize)-1);
    float2 observed = motion.Load(int3(hit,0));
    float2 mismatch = (observed-v)*renderSize*(1-time);
    bool reliable = valid && inside(uvNew) && dot(mismatch,mismatch)<2.25 && depth.Load(int3(hit,0))>0;
    float2 uvOld = uv + time*v;
    float2 uvMid = uv + (time-.5)*v;
    float3 a = oldColor.SampleLevel(bilinear,uvOld,0).rgb;
    float3 b = newColor.SampleLevel(bilinear,uvNew,0).rgb;
    float3 middle = primary.SampleLevel(bilinear,uvMid,0).rgb;
    float3 pair = lerp(a,b,time);
    float agreement = reliable && inside(uvOld) ? 1-smoothstep(.025,.115,errorRGB(a,b)) : 0;
#if DUAL_MID
    // The two neural predictions can disagree near an occlusion. Use the
    // endpoints as a tie-breaker only when both support the same trajectory.
    float3 other = secondary.SampleLevel(bilinear,uvMid,0).rgb;
    float preferOther = saturate(.5 + 4*(errorRGB(middle,pair)-errorRGB(other,pair)));
    middle = lerp(middle,other,lerp(.36,preferOther,agreement));
#endif
    float3 nearer = time<.5 ? a : b;
    bool endOK = time<.5 ? inside(uvOld) : inside(uvNew);
    float w = endOK ? abs(2*time-1) : 0;
    if (!inside(uvMid)) w=1;
    float3 rgb = lerp(middle,nearer,w);
    // Reprojecting a finished midpoint twice can soften fine detail. Where
    // both real frames agree, give their direct samples more weight.
    rgb = lerp(rgb,pair,agreement*lerp(.24,.70,abs(2*time-1)));
    float3 p = oldColor.Load(int3(id.xy,0)).rgb;
    float3 q = newColor.Load(int3(id.xy,0)).rgb;
    if (all(p==q) && errorRGB(primary.Load(int3(id.xy,0)).rgb,q) < .004) rgb=q;
    outputColor[id.xy]=float4(rgb,1);
}
