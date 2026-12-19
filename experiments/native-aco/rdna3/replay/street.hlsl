cbuffer View : register(b0) {
    float4 cam;             // camera x, y, z and yaw
    float4 prevCam;
    float4 timing;          // current and previous cycle angle, jitter in render pixels
    uint baseObject, sphereMesh, aoTaps, unused; float2 resolution,outputSize;
};
struct ModelVertex { float3 pos; float3 normal; float2 uv; float2 ao; uint joints; float4 weights; uint material; };
struct Matrix { float4 a,b,c; };
StructuredBuffer<ModelVertex> vertices : register(t0);
StructuredBuffer<Matrix> bones : register(t3);
Texture2DArray<float4> atlas : register(t4);
SamplerState wrapSampler : register(s1);
Texture2D<float4> sceneColor : register(t1);
Texture2D<float> sceneDepth : register(t2);
SamplerState linearClamp : register(s0);

static const float fovY=1.0;
static const float nearZ=0.1, farZ=140.0;
static const float pi=3.14159265;

float4 project(float3 worldPos,float4 camera) {
    float3 v=worldPos-camera.xyz;
    float sn,cs; sincos(camera.w,sn,cs);
    float z=v.x*sn+v.z*cs;
    float scale=1/tan(fovY*0.5);
    return float4((v.x*cs-v.z*sn)*scale*outputSize.y/outputSize.x, v.y*scale,
                  nearZ*(farZ-z)/(farZ-nearZ),z);
}
struct Vertex {
    float4 pos:SV_Position; float4 previous:TEXCOORD0; float4 current:TEXCOORD1;
    float3 normal:TEXCOORD2; float2 uv:TEXCOORD3; float2 ao:TEXCOORD4; nointerpolation uint material:TEXCOORD5;
};
float3 applyMatrix(Matrix m,float4 v) {return float3(dot(m.a,v),dot(m.b,v),dot(m.c,v));}
Vertex meshVS(uint id:SV_VertexID) {
    ModelVertex v=vertices[id]; Vertex r;
    float3 cur=0,prev=0,n=0;
    [unroll] for(uint i=0;i<4;i++) {
        uint joint=(v.joints>>(8*i))&255;
        Matrix m=bones[baseObject+joint];
        cur+=v.weights[i]*applyMatrix(m,float4(v.pos,1));
        prev+=v.weights[i]*applyMatrix(bones[sphereMesh+joint],float4(v.pos,1));
        n+=v.weights[i]*applyMatrix(m,float4(v.normal,0));
    }
#ifdef GFX1201_REPLAY
    if(unused & 256) {
        float direction=(v.material & 1)?1:-1;
        cur.x+=direction*1.5*sin(2*timing.x);
        prev.x+=direction*1.5*sin(2*timing.y);
    }
#endif
    r.current=project(cur,cam);r.previous=project(prev,prevCam);
    r.pos=r.current;r.pos.xy+=2*timing.zw/resolution*float2(1,-1)*r.pos.w;
    r.normal=n;r.uv=v.uv;r.ao=v.ao;r.material=v.material;return r;
}
struct GBuffer { float4 color:SV_Target0; float depth:SV_Target1; float2 motion:SV_Target2; };
GBuffer meshPS(Vertex v) {
    uint image=v.material&15;
    float4 tex=atlas.Sample(wrapSampler,float3(v.uv,image));
#ifdef GFX1201_REPLAY
    if(unused & 128) tex.rgb*=.65+.35*cos(200*v.uv.x)*cos(200*v.uv.y);
#endif
    if(image==0) clip(tex.a-.48);
    float ao=(v.material&16)?atlas.Sample(wrapSampler,float3(v.ao,1)).r:1;
    float3 n=normalize(v.normal);
    float sun=saturate(dot(n,normalize(float3(-.48,.82,-.42))));
    float3 ambient=lerp(float3(.52,.49,.48),float3(.77,.83,.89),n.y*.5+.5);
    float3 radiance=pow(max(tex.rgb,.001),2.2)*(ambient+float3(.49,.40,.27)*sun)*lerp(.62,1,ao);
    GBuffer g;g.color=float4(radiance,1);g.depth=(unused & 1)?1-v.pos.z:v.pos.z;
    g.motion=(v.previous.xy/v.previous.w-v.current.xy/v.current.w)*float2(.5,-.5);
    if(unused & 4) {
        const float2 prevJitter[8]={float2(.03125,.09259260),float2(-.1875,-.12962961),float2(.3125,.20370370),
            float2(-.3125,-.35185185),float2(.1875,-.01851850),float2(-.0625,.31481487),float2(.4375,-.24074072),float2(-.46875,.42592597)};
        g.motion+=(prevJitter[(unused>>3)&7]-timing.zw)/resolution;
    }
    if(unused & 64) g.motion*=resolution;
    return g;
}
float4 screenVS(uint v:SV_VertexID):SV_Position {
    return float4(v==1?3:-1,v==2?-3:1,0,1);
}
float4 postPS(float4 p:SV_Position):SV_Target {
    float2 uv=p.xy/outputSize;
    // Cancel the raster jitter for the reconstructed color; depth/motion stay on their input grid.
    float2 sampleUV=uv+timing.zw/resolution;
    float depth=sceneDepth.SampleLevel(linearClamp,sampleUV,0);
    float3 color=sceneColor.SampleLevel(linearClamp,sampleUV,0).rgb;
    if(unused & 1) depth=1-depth;
    if(depth==0) color=lerp(float3(.33,.51,.69),float3(.77,.77,.68),saturate(uv.y*1.6));
    else {
        float occlusion=0, bloom=0;
        [loop] for(uint k=0;k<aoTaps;k++) {
            float angle=k*2.399963; float sn,cs; sincos(angle,sn,cs);
            float2 offset=float2(cs,sn)*(2+22*(k+.5)/aoTaps)/resolution;
            float other=sceneDepth.SampleLevel(linearClamp,sampleUV+offset,0);
            if(unused & 1) other=1-other;
            occlusion+=saturate((other-depth)/max(.00005,depth*.10));
            float3 glow=sceneColor.SampleLevel(linearClamp,sampleUV-offset,0).rgb;
            bloom+=max(0,dot(glow,float3(.3,.55,.15))-.68);
        }
        color=color*(1-.26*occlusion/aoTaps)+float3(1,.8,.55)*bloom/aoTaps*.18;
    }
    color=pow(saturate(color),1/2.2);
    // Fixed screen-space health bar and reticle have no geometry motion.
    if(unused & 2) return float4(color,1);
    if(abs(p.y-(outputSize.y-140))<5 && p.x>110 && p.x<520) color=(p.x<423)?float3(.72,.19,.13):.16;
    if(min(abs(p.x-outputSize.x/2),abs(p.y-outputSize.y/2))<1 && max(abs(p.x-outputSize.x/2),abs(p.y-outputSize.y/2))<6) color=.85;
    return float4(color,1);
}
