"""Install a diagnostics-only V2 readback overlay in an isolated v6 export."""
from pathlib import Path
import shutil
from v2_shaders import once


def overlay(root):
    src=root/'experiments/native-aco'
    tensor=src/'TensorAudit.h'
    t=once(tensor.read_text(),'for (auto& s : samples)', '''unsigned wideUnet=0;
    for (auto& s : samples)''')
    t=once(t,'const size_t stride = size_t(s.width) * 16;', '''const size_t stride = size_t(s.width) * 16;
        const bool wide=std::string_view(s.stage)=="unet" && s.width==960 && s.height==540 && s.blocks==1;
        const unsigned occurrence=wide ? ++wideUnet : 0;
        const bool even=occurrence==1 && GetEnvironmentVariableW(L"XEFG_V2_EVEN",nullptr,0);
        const bool lane=occurrence==2 && GetEnvironmentVariableW(L"XEFG_V2_LANE",nullptr,0);
        if ((even || lane) && (s.pitch!=978 || s.rows!=544)) throw std::runtime_error("tensor extent");''')
    # Invert physical order by traversing the stored groups, independent of
    # shader address calculations. Ignore only the original padding.
    t=once(t,'std::memcpy(dest,ptr+start*16,stride);','''if (even) {
                        for (UINT group=0;group<60;++group)
                            for (UINT side=0;side<2;++side)
                                for (UINT k=0;k<8;++k)
                                    std::memcpy(dest+(16*group+2*k+side)*16,
                                        ptr+(start+16*group+8*side+k)*16,16);
                    } else if (lane) {
                        for (UINT group=0;group<60;++group)
                            for (UINT octet=0;octet<32;++octet)
                                std::memcpy(dest+(group*16+octet%16)*16+(octet/16)*8,
                                    ptr+(start+group*16)*16+octet*8,8);
                    } else std::memcpy(dest,ptr+start*16,stride);''')
    tensor.write_text(t)
    shutil.copyfile(Path(__file__).with_name('v2_observe.h'),src/'v2_observe.h')
    layer=src/'LayerProbe.h'
    s=once(layer.read_text(),'#include "ProjectionAudit.h"',
           '#include "v2_observe.h"\n#include "ProjectionAudit.h"')
    s=once(s,'const UINT height = desc.Width == 960 ? 540 : 720;',
           'const UINT height = desc.Width == 1920 ? 1080 : desc.Width == 960 ? 540 : 720;')
    s=once(s,'desc.Width != 1720)','desc.Width != 1720 && desc.Width != 1920)')
    s=once(s,'// Hash the complete logical tensor.', '''if (V2Observe::Enabled(L"XEFG_V2_CAPTURE")) {
            if (rowBytes!=1920*16 || rowPitch!=rowBytes || tailBytes!=1920*1080*16)
                throw std::runtime_error("unexpected capture extent");
            V2Observe::Print(batch,phase,src);
        }
        if (V2Observe::Enabled(L"XEFG_V2_COUNT")) {
            if (rowBytes!=1920*16 || rowPitch!=rowBytes || tailBytes!=1920*1080*16)
                throw std::runtime_error("unexpected vote extent");
            V2Observe::Votes(batch,phase,reinterpret_cast<const UINT*>(src));
        }
        // Hash the complete logical tensor.''')
    layer.write_text(s)
    probe=src/'ProjectionAudit.h'
    s=probe.read_text()
    old='for (int j = 0; j < 4; ++j) emit(-1, -1, j, 0, p[j]);'
    s=once(s,old,'''if (V2Observe::Enabled(L"XEFG_V2_CAPTURE")) {
            auto& classes=V2Observe::classes;
            if (!classes.empty()) throw std::runtime_error("stale observations");
            classes.resize(Pixels);
            for (UINT i=0; i<Pixels; ++i) {
                UINT pre=0, packed=0;
                if (p[3][i]>>30) throw std::runtime_error("unexpected D alpha");
                for (int j=0; j<3; ++j) {
                    UINT a=p[j][i]>>30;
                    if (a!=0 && a!=3) throw std::runtime_error("unexpected marker");
                    pre|=(a==3u)<<j;
                    packed|=(((p[j][i]^p[j+1][i])&0x3fffffff)==0)<<j;
                }
                classes[i]=uint8_t(pre|(packed<<3));
            }
            // Compare every original R10 colour, including the materialized D.
            // The readback is never modified. Only our CPU scratch has alpha cleared.
            for (int j=0; j<4; ++j) {
                for (UINT i=0;i<Pixels;++i) tmp[i]=p[j][i]&0x3fffffff;
                emit(-1,-1,j,0,tmp.data());
            }
            for(auto& b:buffers) b->Unmap(0,nullptr);
            count=0;
            return;
        }
        '''+old+'''
        if (V2Observe::Enabled(L"XEFG_V2_FIXED")) {
            UINT hits=0;
            for (UINT i=0;i<Pixels;++i) {
                const UINT anchor=(i/3840&~1u)*3840+(i%3840&~1u);
                const UINT flag=p[2][anchor]>>30;
                if ((flag!=0 && flag!=3) || (anchor!=i && p[2][i]>>30))
                    throw std::runtime_error("invalid fixed-position code");
                hits+=flag==3;
                tmp[i]=p[2][i]&0x3fffffff;
            }
            emit(2,-1,2,hits,tmp.data());
            for (UINT i=0;i<Pixels;++i) {
                const UINT x=i%3840,y=i/3840;
                const UINT top=i-(x%2)-3840*(y%2);
                tmp[i]=(p[2][top]>>30)==3 ? p[2][i]&0x3fffffff : p[3][i];
            }
            emit(2,3,3,hits,tmp.data());
            for(auto& b:buffers) b->Unmap(0,nullptr);
            count=0;
            return;
        }''')
    s=once(s,old,'''if (V2Observe::Enabled(L"XEFG_V2_DUAL") || V2Observe::Enabled(L"XEFG_V2_CAM")) {
            const bool dual=V2Observe::Enabled(L"XEFG_V2_DUAL");
            UINT *cam=nullptr;
            if (!dual) TensorAudit::Check(V2Observe::camera->Map(0,nullptr,reinterpret_cast<void**>(&cam)));
            UINT copiedB=0, copiedC=0, copiedCam=0;
            for (UINT j=0;j<4;++j) {
                for (UINT i=0;i<Pixels;++i) {
                    const UINT a=p[0][i]>>30, c=p[2][i]>>30;
                    const UINT top=i-(i%2)-3840*((i/3840)%2);
                    if ((a && (!dual || a!=3)) || (c!=0 && c!=3 && (dual || c!=2)) ||
                        a!=(p[0][top]>>30) || c!=(p[2][top]>>30))
                        throw std::runtime_error("nonuniform quad code");
                    if (j==0) tmp[i]=p[0][i]&0x3fffffff;
                    if (j==1) { tmp[i]=a ? p[0][i]&0x3fffffff : p[1][i]; copiedB+=a!=0; }
                    if (j==2) tmp[i]=p[2][i]&0x3fffffff;
                    if (j==3) {
                        tmp[i]=c==3 ? p[2][i]&0x3fffffff : c==2 ? cam[i]&0x3fffffff : p[3][i];
                        copiedC+=c==3; copiedCam+=c==2;
                    }
                }
                emit(-1,-1,j,0,tmp.data());
            }
            if (cam) V2Observe::camera->Unmap(0,nullptr);
            std::printf("v2copies,%d,%d,%u,%u,%u\\n",batch,phase,copiedB,copiedC,copiedCam);
            for(auto& b:buffers) b->Unmap(0,nullptr);
            count=0;
            return;
        }
        '''+old)
    probe.write_text(s)
    direct=root/'src/DirectOutput.h'
    direct.write_text(once(direct.read_text(),'bool pairProjection = false;',
                           'bool pairProjection = false; ID3D12Resource* auditCamera = nullptr;'))
    fg=root/'src/FrameGenerator.cpp'
    fg.write_text(once(fg.read_text(encoding='utf-8'),'direct.fuseTail = fuseTail;',
                       'direct.fuseTail = fuseTail; direct.auditCamera = context->frames[context->current].backbuffer.Get();'),
                  encoding='utf-8')
    port=root/'src/NetworkPort.cpp'
    s=port.read_text(encoding='utf-8')
    hook='if (fullFrame && LayerProbe::active) ProjectionAudit::Begin();'
    s=once(s,hook,hook+'''
        if (fullFrame && LayerProbe::active && V2Observe::Enabled(L"XEFG_V2_CAM")) {
            if (!fusionScope || !r.pairProjection) throw std::runtime_error("unexpected camera route");
            V2Observe::CopyCamera(r.list,fusionScope->auditCamera,barrier);
        }''')
    old='if ((qhd || t.cell) && GetEnvironmentVariableW(L"XEFG_REFERENCE_TAIL", nullptr, 0)) return false;'
    s=once(s,old,old+'''
        if (r.pairProjection && V2Observe::Enabled(L"XEFG_V2_DECLINE")) return false;''')
    port.write_text(s,encoding='utf-8')
