#pragma once
// Separate validation path only. For multiplier n, input f uses animation tick n*f.
// Render the missing integer ticks without feeding any reference back to either backend.
template<class Allocate>
void scoreMidpoints(Queue& gpu, Street& street, View view, unsigned f, unsigned n,
                    ImageAudit& output, Allocate allocate) {
    ImageAudit ref;
    BYTE* gen=nullptr;
    HR(output.buffer->Map(0,nullptr,reinterpret_cast<void**>(&gen)));
    D3D12_RANGE none{};
    std::vector<int16_t> prior(size_t(W)*H*3);
    for (unsigned k=1;k<=n;++k) {
        const unsigned tick=(f-1)*n+k;
        BYTE* truth=nullptr;
        if (k<n) {
            auto cmd=gpu.open(7);
            view.timing.x=angle(f-1)+float(k)/n*(6.28318530718f/period);
            view.cam=camera(view.timing.x,true);
            street.draw(cmd,tick,view);
            ref.copy(gpu.device.Get(),cmd,{{street.input[tick%2].color.Get(),read}},allocate);
            gpu.submit(7);
            gpu.drain();
            HR(ref.buffer->Map(0,nullptr,reinterpret_cast<void**>(&truth)));
        }
        uint64_t sum=0,hud=0,channels=uint64_t(W)*H*3;
        uint32_t hist[1024]{}, delta[2047]{};
        auto& layout=output.layouts[k-1];
        if (flag("LAB_CADENCE")) {
            // Save three horizontal strips per phase plus the independently
            // rendered reference. Readback is only done in the scoring pass.
            if (W!=3840 || H!=2160 || f<64 || f>=72) throw std::runtime_error("cadence geometry");
            auto file=fopen("cadence.r10",f==64 && k==1?"wb":"ab");
            if (!file) throw std::runtime_error("cadence file");
            auto strip=[&](BYTE* data,const auto& shape) {
                for (unsigned center:{H/4,H/2,3*H/4})
                    for (unsigned row=center-48;row<center+48;++row)
                        if (fwrite(data+shape.Offset+size_t(row)*shape.Footprint.RowPitch,4,W,file)!=W)
                            throw std::runtime_error("cadence write");
            };
            strip(gen,layout);
            if (k<n) strip(truth,ref.layouts[0]);
            if (fclose(file)) throw std::runtime_error("cadence close");
        }
#ifdef FUSION_REPLAY
        // Capture only during the separate scoring replay, never the timed run.
#ifdef MLFG_PROBE
        if (f==65 && n==6 && k<n) {
#else
        if (f==64 && k==n-1 && flag("LAB_CAPTURE")) {
#endif
            auto dump=[&](const char* name, BYTE* data, const auto& shape) {
                if (shape.Footprint.RowPitch!=W*4) throw std::runtime_error("unexpected capture pitch");
                std::ofstream file(std::string(name)+std::to_string(k)+".r10",std::ios::binary);
                file.exceptions(std::ios::badbit|std::ios::failbit);
                file.write(reinterpret_cast<const char*>(data+shape.Offset),size_t(W)*H*4);
                file.close();
            };
            dump("output",gen,layout);
            dump("reference",truth,ref.layouts[0]);
        }
#endif
        for (unsigned y=0;y<H;++y) {
            auto a=reinterpret_cast<const uint32_t*>(gen+layout.Offset+size_t(y)*layout.Footprint.RowPitch);
            auto b=k==n ? a : reinterpret_cast<const uint32_t*>(truth+ref.layouts[0].Offset+
                                                                size_t(y)*ref.layouts[0].Footprint.RowPitch);
            for (unsigned x=0;x<W;++x) {
                bool barPixel=y>=H-145 && y<H-135 && x>=110 && x<520;
                int dx=abs(int(2*x+1)-int(W)),dy=abs(int(2*y+1)-int(H));
                bool reticle=std::min(dx,dy)<2 && std::max(dx,dy)<12;
                for (int c=0;c<3;c++) {
                    int err=int((a[x]>>(10*c))&1023)-int((b[x]>>(10*c))&1023);
                    auto& last=prior[(size_t(y)*W+x)*3+c];
                    ++hist[abs(err)];
                    ++delta[abs(err-last)];
                    last=int16_t(err);
                    sum+=err*err;
                    if ((barPixel || reticle) && err) ++hud;
                }
            }
        }
        auto percentile=[&](auto& bins,int p) {
            uint64_t seen=0;
            for (unsigned j=0;j<std::size(bins);++j)
                if ((seen+=bins[j])*100>=channels*p) return j;
            throw std::runtime_error("incomplete histogram");
        };
        fprintf(harnessLog,"quality,%u,%u,%llu,%llu,%u,%u,%llu\n",f,k,sum,channels,
                percentile(hist,99),percentile(delta,95),hud);
        if (k<n) {
            BYTE digest[32]{};
            auto& shape=ref.layouts[0];
            if (shape.Footprint.RowPitch!=W*4 || BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
                truth+shape.Offset,W*H*4,digest,32)) throw std::runtime_error("reference hash");
            fprintf(harnessLog,"reference,%u,%u,",f,k);
            for (auto byte:digest) fprintf(harnessLog,"%02x",byte);
            fputc('\n',harnessLog);
            ref.buffer->Unmap(0,&none);
        }
    }
    output.buffer->Unmap(0,&none);
}
