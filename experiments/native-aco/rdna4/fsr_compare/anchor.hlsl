// Baseline for testing shared midpoint cost. Input motion is current -> previous in UV.
// At time t solve currentUV = targetUV - (1-t)*motion(currentUV).
Texture2D<float4> previousColor : register(t0);
Texture2D<float4> currentColor : register(t1);
Texture2D<float4> middleColor : register(t2);
Texture2D<float2> motion : register(t3);
Texture2D<float> reversedDepth : register(t4);
SamplerState linearClamp : register(s0);
SamplerState pointClamp : register(s1);
RWTexture2D<float4> outputColor : register(u0);
cbuffer Params : register(b0) {
    float2 pixel;
    float2 jitterUV;
    float t;
};
#if SPLAT
RWTexture2D<uint> field : register(u1);
[numthreads(8,8,1)]
void clearField(uint3 tid:SV_DispatchThreadID) {
    uint w,h;
    field.GetDimensions(w,h);
    if (tid.x<w && tid.y<h) field[tid.xy]=0;
}
[numthreads(8,8,1)]
void project(uint3 tid:SV_DispatchThreadID) {
    uint w,h;
    field.GetDimensions(w,h);
    if (tid.x>=w || tid.y>=h) return;
    float2 mv=motion.Load(int3(tid.xy,0));
    float z=reversedDepth.Load(int3(tid.xy,0));
    if (z<=0 || !all(isfinite(mv))) return;
    float2 landing=float2(tid.xy)+.5+((1-t)*mv-jitterUV)*float2(w,h);
    if (any(landing<0) || any(landing>=float2(w,h))) return;
    // The winner indexes a single motion vector. Do not mix X and Y from tied surfaces.
    uint priority=1+uint(1022*saturate(1+log2(z)/20));
    uint key=(priority<<22)|(tid.y*w+tid.x);
    InterlockedMax(field[uint2(landing)],key);
}
#endif
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID) {
    float2 uv = (tid.xy + .5) * pixel;
    float2 v = motion.SampleLevel(pointClamp, uv + jitterUV, 0);
    float2 q = uv - (1-t)*v;
    float2 corrected = motion.SampleLevel(pointClamp, q + jitterUV, 0);
    float2 delta = (corrected-v) / pixel;
    if (dot(delta,delta) < 16) v = corrected;
#if SPLAT
    uint wField,hField;
    field.GetDimensions(wField,hField);
    uint key=field[uint2(uv*float2(wField,hField))];
    if (key!=0) {
        uint index=key & 0x3fffff;
        v=motion.Load(int3(index%wField,index/wField,0));
    }
#endif
#if REFINE
    // Approximate inverse of a forward projection. Distinct surfaces can land at
    // the same output pixel. Prefer the nearest converged surface, not the
    // velocity that happened to occupy this pixel at the current endpoint.
    float2 span = abs(v / pixel);
    float radius = clamp(max(span.x,span.y)*(1-t), 3, 48);
    float2 taps[6] = { float2(0,0), float2(1,0), float2(-1,0),
                       float2(0,1), float2(0,-1), float2(0,0) };
    float bestZ = -1;
    float2 resultV = v;
    [unroll] for (int i=0;i<6;i++) {
        float2 seed = i == 0 ? v : (i == 5 ? corrected :
            motion.SampleLevel(pointClamp, uv + jitterUV + radius*pixel*taps[i],0));
        float2 query = uv - (1-t)*seed;
        float2 mv = motion.SampleLevel(pointClamp, query + jitterUV,0);
        float d = reversedDepth.SampleLevel(pointClamp, query + jitterUV,0);
        float2 residual = (1-t)*(mv-seed)/pixel;
        bool valid = all(query>=0) && all(query<=1) && dot(residual,residual)<2.25;
        if (valid && d > bestZ) {
            bestZ = d;
            resultV = mv;
        }
    }
    v = resultV;
#endif
    float2 center = uv + (t-.5)*v;
    float2 endUV = uv + (t < .5 ? t : t-1)*v;
    float3 endColor;
    [branch] if (t < .5) endColor = previousColor.SampleLevel(linearClamp,endUV,0).rgb;
    else endColor = currentColor.SampleLevel(linearClamp,endUV,0).rgb;
    float3 mid = middleColor.SampleLevel(linearClamp,center,0).rgb;
    float w = abs(2*t-1);
    if (any(endUV < 0) || any(endUV > 1)) w=0;
    if (any(center < 0) || any(center > 1)) w=1;
    float3 outRgb = lerp(mid,endColor,w);
#if REFINE || SPLAT
    float3 old = previousColor.Load(int3(tid.xy,0)).rgb;
    float3 cur = currentColor.Load(int3(tid.xy,0)).rgb;
    float3 anchor = middleColor.Load(int3(tid.xy,0)).rgb;
    // Only protect stationary samples with support from the independent midpoint.
    if (all(old==cur) && all(abs(cur-anchor)<1.5/1023.0)) outRgb=cur;
#endif
    outputColor[tid.xy] = float4(outRgb,1);
}
