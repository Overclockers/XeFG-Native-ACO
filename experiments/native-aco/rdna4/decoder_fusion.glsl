
// A subgroup owns four rows. Each WMMA column holds a pixel and
// lanes x and x+16 hold its low and high eight output channels.
void main() {
    uvec2 base=gl_WorkGroupID.xy*uvec2(30,14);
    fillWindow(base);
    barrier();
    uint lane=gl_SubgroupInvocationID,halfWave=lane/16,first=4*gl_SubgroupID;
    for(uint side=0;side<2;side++) {
        C sum[4];
        [[unroll]] for(uint j=0;j<4;j++) sum[j]=C(0);
        [[unroll]] for(uint tap=0;tap<9;tap++) {
            A filter9;
            coopMatLoad(filter9,weights,tap*64,4,gl_CooperativeMatrixLayoutRowMajor);
            [[unroll]] for(uint j=0;j<4;j++) {
                B input9;
                uint start=(first+j+tap/3+1)*36+16*side+tap%3+1;
                coopMatLoad(input9,window,start,1,gl_CooperativeMatrixLayoutColumnMajor);
                sum[j]=coopMatMulAdd(filter9,input9,sum[j]);
            }
        }
        [[unroll]] for(uint j=0;j<4;j++) {
            uvec2 q=uvec2(0);
            [[unroll]] for(uint k=0;k<8;k++) {
                uint c=halfWave*8+k;
                int value=int(float(sum[j][k])*affine[c]+affine[16+c]);
                q[k/4]|=uint(clamp(value,0,127))<<(8*(k%4));
            }
            uvec2 pos=uvec2(16*side+lane%16,first+j),p=base+pos;
            bool valid=p.x>0 && p.x<=width && p.y>0 && p.y<=height;
            stage9[halfWave][pos.y*32+pos.x]=valid?q:uvec2(0);
            if(auditPitch!=0 && valid && pos.x>0 && pos.x<=30 && pos.y>0 && pos.y<=14)
                layer9[2*(p.y*auditPitch+p.x)+halfWave]=q;
        }
    }
    barrier();
    for(uint side=0;side<2;side++) {
        C sum[4];
        [[unroll]] for(uint j=0;j<4;j++) sum[j]=C(0);
        [[unroll]] for(uint tap=0;tap<9;tap++) {
            A filter10;
            coopMatLoad(filter10,weights10,tap*64,4,gl_CooperativeMatrixLayoutRowMajor);
            [[unroll]] for(uint j=0;j<4;j++) {
                uint row=min(first+j,13u)+tap/3;
                uvec2 bytes=stage9[halfWave][row*32+side*14+lane%16+tap%3];
                B activation;
                [[unroll]] for(uint k=0;k<8;k++) activation[k]=int8_t(bytes[k/4]>>(8*(k%4)));
                sum[j]=coopMatMulAdd(filter10,activation,sum[j]);
            }
        }
        [[unroll]] for(uint j=0;j<4;j++) {
            uvec2 pos=uvec2(side*14+lane%16,first+j),p=base+pos;
            if((side==0 || pos.x>=16) && pos.y<14 && p.x<width && p.y<height) {
                uvec2 q=uvec2(0);
                [[unroll]] for(uint k=0;k<8;k++) {
                    uint c=halfWave*8+k;
                    int value=int(float(sum[j][k])*affine10[c]+affine10[16+c]);
                    q[k/4]|=(uint(clamp(value,-128,127))&255u)<<(8*(k%4));
                }
                finalBytes[2*((p.y+1)*dstPitch+p.x+1)+halfWave]=q;
            }
        }
    }
}
