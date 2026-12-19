#define ROOT "RootConstants(num32BitConstants=48,b0),DescriptorTable(SRV(t0)),DescriptorTable(SRV(t1)),DescriptorTable(SRV(t2)),DescriptorTable(UAV(u0))"
cbuffer Root : register(b0) { uint4 args[12]; }
Texture2D<uint4> tex : register(t0);
StructuredBuffer<uint> a : register(t1);
StructuredBuffer<uint> b : register(t2);
RWTexture2D<uint4> dst : register(u0);
[RootSignature(ROOT)] [numthreads(128,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    dst[id.xy] = tex.Load(int3(id.xy,0)) + args[id.x % 12] + a[id.x] + b[id.y];
}
