RWStructuredBuffer<uint4> scratch : register(u0);
cbuffer Settings : register(b0) { uint iteration; };
[numthreads(128,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint i=id.x;
    if (iteration==0) scratch[i]=uint4(i,i*71,i*1031,~i);
    else scratch[i]=scratch[i].wxyz*1664525u+1013904223u;
}
