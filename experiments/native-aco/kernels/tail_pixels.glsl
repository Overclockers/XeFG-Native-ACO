// Linear lanes produce consecutive pixels of the convolution's input window.
// The source tensor has a persistent one-pixel zero border at offset (0,0).
#ifdef HORIZONTAL_PASS
shared i16vec4 horizontal[4][span*(cells+1)];
void prepareHorizontal(ivec2 base,int ix) {
    ivec2 end=(ivec2(width,height)+1)/2+1;
    for(int i=ix;i<cellCols*(cells+1);i+=128) {
        ivec2 cell=ivec2(i%cellCols,i/cellCols);
        ivec2 lo=min(base/2+cell,end);
        uvec4 a=pixels[lo.y*lowPitch+lo.x];
        uvec4 b=pixels[lo.y*lowPitch+min(lo.x+1,end.x)];
        int dst=cell.y*span+2*cell.x;
        [[unroll]] for(int k=0;k<4;k++) {
            i16vec4 left=signedBytes(a[k]), right=signedBytes(b[k]);
            horizontal[k][dst]=3s*left+right;
            horizontal[k][dst+1]=left+3s*right;
        }
    }
}
#endif

void preparePixels(ivec2 base,int ix) {
#ifdef HORIZONTAL_PASS
    prepareHorizontal(base,ix);
    barrier();
#endif
    for(int i=ix;i<span*extent;i+=128) {
        ivec2 offset=ivec2(i%span,i/span), pos=base+offset-1;
        uvec4 encoded=uvec4(0);
        if(all(greaterThanEqual(pos,ivec2(0))) && all(lessThan(pos,ivec2(width,height)))) {
            uvec4 skip=texelFetch(skipImage,pos,0);
#ifdef HORIZONTAL_PASS
            int row=offset.y/2+(offset.y&1);
            int nearAt=row*span+offset.x, stepY=(offset.y&1)==0 ? span : -span;
#else
            ivec2 parity=offset&1, nearest=base/2+offset/2+parity;
            int nearAt=nearest.y*int(lowPitch)+nearest.x;
            int stepX=1-2*parity.x, stepY=(1-2*parity.y)*int(lowPitch);
            uvec4 a=pixels[nearAt], b=pixels[nearAt+stepX];
            uvec4 c=pixels[nearAt+stepY], d=pixels[nearAt+stepY+stepX];
#endif
            [[unroll]] for(int k=0;k<4;k++) {
#ifdef HORIZONTAL_PASS
                i16vec4 total=3s*horizontal[k][nearAt]+horizontal[k][nearAt+stepY];
#else
                i16vec4 total=9s*signedBytes(a[k])+3s*(signedBytes(b[k])+signedBytes(c[k]))+signedBytes(d[k]);
#endif
                encoded[k]=pack32(u8vec4(clamp(signedBytes(skip[k])+total/16s,0s,127s)));
            }
            if(auditPitch!=0 && all(greaterThan(offset,ivec2(0))) && all(lessThanEqual(offset,ivec2(columns,side))))
                interpolated[(pos.y+1)*auditPitch+pos.x+1]=encoded;
        }
#ifdef COLUMN_LOAD
        neighborhood[i]=encoded;
#else
        neighborhood[0][i]=encoded.xy;
        neighborhood[1][i]=encoded.zw;
#endif
    }
}
