"""Run without GPU, native DLLs or the external fixture."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import unittest
from unittest.mock import patch

from profile_check import read, check, projections
from replay import images, metrics, compare, check_route, check_schedule, rows
from matrix import cases, expected_path
from fusion_cost import axis, interval
from projection import decode_split
from candidate import build, E26B
from study import trial_route


class ReplayTests(unittest.TestCase):
    def test_rebased_trial_control(self):
        from candidate import REBASED, REBASED_FEATURES
        for tag in REBASED_FEATURES:
            cfg=dict(revision=REBASED,variants={'784':dict(variant=tag,id=783)})
            self.assertEqual(trial_route(cfg),['--expect','fused-785-pair'])
            with self.assertRaises(ValueError):
                trial_route(dict(cfg,revision=E26B))
        with self.assertRaises(ValueError):
            trial_route(dict(cfg,variants={'784':dict(variant='783-stagedgather',id=783)}))

    def test_grouped_projection_masks(self):
        from descriptor_evidence import write_counts
        from projection import grouped_d
        src=''.join(f'OpSelectionMerge %p{i}_join None\n'
                    f'OpBranchConditional %p{i}_yes %p{i}_join %p{i}_writes\n'
                    f'%p{i}_writes = OpLabel\n'
                    f'               OpImageWrite %53 %{2279+8*i} %{2286+8*i} NonPrivateTexel\n'
                    f'OpBranch %p{i}_join\n%p{i}_join = OpLabel\n' for i in range(4))
        for width in (2,4):
            text=grouped_d(src,width)
            self.assertEqual(text.count('OpBranchConditional'),4//width)
            for mask in range(16):
                bits={f'%p{i}_yes':bool(mask & (1<<i)) for i in range(4)}
                writes=[]
                for line in text.splitlines():
                    ops=line.split()
                    if 'OpLogicalAnd' in ops:
                        bits[ops[0]]=bits[ops[4]] and bits[ops[5]]
                    elif ops[0]=='OpBranchConditional':
                        skip=bits[ops[1]]
                    elif ops[0]=='OpImageWrite' and not skip:
                        writes.append((int(ops[2][1:])-2279)//8)
                expected=[i for i in range(4) if not all(mask & (1<<j)
                          for j in range(i//width*width,i//width*width+width))]
                self.assertEqual(writes,expected)
                counts=write_counts([int(i==mask) for i in range(16)])
                self.assertEqual(counts['pixel'],4-mask.bit_count())
                self.assertEqual(counts['row' if width==2 else 'quad'],len(writes))
            with self.assertRaises(ValueError):
                grouped_d(src.replace('%2286','%9999'),width)
        with self.assertRaises(ValueError):
            write_counts([1]*15)
        with self.assertRaises(ValueError):
            build('BadMask',['783-quadd'],None,None,projection_masks=True)

    def test_shared_projection_marker(self):
        from projection import shared_marker
        stores=''.join(f'%p{i}_alpha = OpSelect %18 %p{i}_yes %208 %666\n'
                       f'%p{i}_c = OpCompositeInsert %36 %p{i}_alpha %{2284+8*i} 3\n'
                       f'               OpImageWrite %54 %{2279+8*i} %p{i}_c NonPrivateTexel\n'
                       for i in range(4))
        branch='OpSelectionMerge %p3_join None\nOpBranchConditional %skipD3 %p3_join %p3_writes\n'
        code=shared_marker(stores+branch)
        self.assertEqual(code.count('OpSelect %18 %skipD3 '),1)
        self.assertEqual(code.count('OpCompositeInsert %36 %quadAlpha '),4)
        self.assertTrue(code.endswith(branch))
        with self.assertRaises(ValueError):
            shared_marker(stores.replace('%2284','%222')+branch)
        for mask in range(16):
            c=[1,2,3,4]
            d=[x if mask & (1<<i) else x+4 for i,x in enumerate(c)]
            materialized=d if mask!=15 else None
            self.assertEqual([c[i] if mask==15 else materialized[i] for i in range(4)],d)

    def test_direct_intervals(self):
        from traffic_evidence import phase_times, longest_batch
        data=[['rate',2000]]+[['ticks',i,0,10,11,15,17,23,26,34,39] for i in range(65)]
        record={'fg':{'mean':9},'batch':{'mean':19.5}}
        result=phase_times(data,record,1)
        self.assertEqual({k:v['mean'] for k,v in result.items()},
                         dict(draw=5,phase1=2,phase2=3,phase3=4,gaps=3,join=2.5))
        with self.assertRaises(ValueError):
            phase_times(data,dict(record,batch={'mean':18.5}),1)
        data.append(['cpurate',10000])
        for i in (1,2,3):
            data.extend([['cpu',64,i,100,125],['submit',64,i,135,140]])
        peak=longest_batch(data,dict(index=7,arm='A',load='idle'),Path('example'))
        self.assertEqual((peak['frame'],peak['batch_ms'],peak['gap3'],peak['cpu_before_submit3']),
                         (64,19.5,1.5,1))
        with self.assertRaises(ValueError):
            longest_batch(data[:-1],dict(index=7,arm='A',load='idle'),Path('example'))

    def test_queue_calibration(self):
        from queue_trace import analyze
        data=[['rate','1000'],['cpurate','10000'],
              ['calibration','begin','100','1000','410','1050','2000'],
              ['calibration','end','2000','20000','4210','20050','2000']]
        for i in range(66):
            t=100+i*20
            data.append(['ticks',i,*[t+j for j in range(0,18,2)]])
            data.append(['compute',i,*[2*(t+100)+j for j in (2,4,10,12,18,20,26,28)]])
        result=analyze(data,2)
        self.assertAlmostEqual(result['fg_overlap_fraction'],.5)
        self.assertAlmostEqual(result['calibration_drift_us'],0)
        self.assertAlmostEqual(result['post_fg_ms'],2)
        self.assertAlmostEqual(result['fg'][0]['earlier_chunk_ms'],0)
        # Delay the first compute chunk through the first FG window.
        delayed=[r.copy() for r in data]
        for row in delayed:
            if row[0]=='compute':
                row[3]=row[4]
        self.assertAlmostEqual(analyze(delayed,2)['fg'][0]['earlier_chunk_ms'],1)
        delayed[-1][2]-=40
        with self.assertRaises(ValueError):
            analyze(delayed,2)
        with self.assertRaises(ValueError):
            analyze(data[:-1],2)
        with self.assertRaises(ValueError):
            analyze(data+[data[-1]],2)

    def test_controlled_traffic(self):
        check_schedule([], 'light')
        for load,parts in [('async3','3000'),('async6','3111'),('async9','3222'),
                           ('async','6222'),('variable','6222')]:
            row=['schedule','cal',*parts]
            check_schedule([row],load)
            for invalid in ([],[row,row],[row[:-1]],[row[:2]+list('1111')]):
                with self.assertRaises(ValueError):
                    check_schedule(invalid,load)
            with self.assertRaises(ValueError):
                check_schedule([row],'light')

    def test_multiplier_traffic(self):
        for n,parts in [(2,'66'),(3,'633'),(4,'6222'),(5,'61212'),(6,'611112')]:
            row=['schedule','cal',*parts]
            check_schedule([row],'async',n)
            with self.assertRaises(ValueError):
                check_schedule([row],'async',2 if n!=2 else 6)
        check_schedule([['schedule','cal',*'301011']],'async6',6)
        with self.assertRaises(ValueError):
            check_schedule([['schedule','cal',*'621111']],'async',6)

    def test_combined_multiplier_coverage(self):
        with TemporaryDirectory(dir=Path(__file__).parent) as name:
            root=Path(name)
            def trace(n,paired,broken=False):
                feature,tail=(784,785) if paired else (783,758)
                lines=[]
                for p in range(1,n):
                    lines.extend([f'physical,64,{p},0,{feature},240,68,1,1',
                                  f'physical,64,{p},1,{tail},120,135,1,1'])
                    for i in range(30 if p==1 else 14):
                        idx=0 if broken and p==n-1 and i==12 else i
                        lines.append(f'tensor,{idx},unet,960x540x16,'+'0'*64)
                return '\n'.join(lines)+'\n'
            with patch('profile_check.projections',return_value={}):
                for n in range(2,7):
                    for broken in (False,True):
                        for arm in 'AB':
                            (root/f'check-{arm}.txt').write_text(trace(n,arm=='B',broken))
                        args=(root,n,1,'combined','fused-785-pair')
                        if broken:
                            with self.assertRaises(ValueError):
                                check(*args,paired='multipliers',write=False)
                        else:
                            result=check(*args,paired='multipliers',write=False)
                            self.assertEqual(result['intermediate_tensors'],30+14*(n-2))

    def test_weight_load_permutation(self):
        for tile in range(5):
            addresses=[]
            for lane in range(32):
                channels=[]
                for j in (0,2):
                    word=4*tile+j+lane//16
                    row=4*(4*tile+j)+lane//4
                    index=row*4+lane%4
                    self.assertEqual(index,16*word+lane%16)
                    channels.append(word)
                    addresses.append(index)
                self.assertEqual(channels,[4*tile+lane//16,4*tile+2+lane//16])
            self.assertEqual(sorted(addresses),list(range(64*tile,64*(tile+1))))
        writers=[16*y+x for y in range(8) for x in range(16) if 16*y+x<80]
        self.assertEqual(writers,list(range(80)))

    def test_depth_gather(self):
        from depth_gather import component, stencil
        for dx,dy in ((0,0),(1,0),(0,1),(1,1)):
            taps=[]
            for i in range(4):
                x=dx if i%2 else -1
                y=dy if i//2 else -1
                taps.append([(x,y+1),(x+1,y+1),(x+1,y),(x,y)])
            for i in range(4):
                x,y=i%2,i//2
                self.assertEqual(taps[i][component(1-x,1-y)],(dx*x,dy*y))
                for c,(u,v) in enumerate(((-1,-1),(1,-1),(-1,1),(1,1))):
                    self.assertEqual(taps[c][stencil(x,y,c,dx,dy)],(dx*x+u,dy*y+v))

    def test_paired_tail_trials(self):
        cfg={'revision':E26B,'variants':{'785':{'variant':'758-weights','id':758}}}
        self.assertEqual(trial_route(cfg),['--expect','fused-785-pair'])
        for bad in (dict(cfg,revision='other'),dict(cfg,variants={'758':cfg['variants']['785']})):
            with self.assertRaises(ValueError):
                trial_route(bad)
        with self.assertRaises(ValueError):
            build('BadTail',['758-joint','783-sparse'],None,None)
        with self.assertRaises(ValueError):
            build('BadTail',['758-loop'],None,None,paired=True)

    def test_paired_feature_trials(self):
        feature={'variant':'783-words','id':783}
        cfg={'revision':E26B,'variants':{'784':feature}}
        self.assertEqual(trial_route(cfg),['--expect','fused-785-pair'])
        for tag in ('linear','ahead','stage','gather','stagedgather'):
            trial=dict(cfg,variants={'784':dict(feature,variant='783-'+tag)})
            self.assertEqual(trial_route(trial),['--expect','fused-785-pair'])
            with self.assertRaises(ValueError):
                trial_route(dict(trial,revision='unverified'))
        for bad in (dict(cfg,paired=True),dict(cfg,graph='reuse'),dict(cfg,variants={'785':feature}),
                    dict(cfg,variants={'784':dict(feature,id=758)})):
            with self.assertRaises(ValueError):
                trial_route(bad)
        with self.assertRaises(ValueError):
            trial_route(cfg,3440)
        with self.assertRaises(ValueError):
            build('BadFeature',['783-both','758-joint'],None,None)
        for fault in ('missing784','missing785','missing786','decline785','copy'):
            with self.assertRaises(ValueError):
                trial_route(dict(cfg,fault=fault))
            with self.assertRaises(ValueError):
                build('BadProbe',['783-stagedgather'],None,None,probe=True,fault=fault)
            with self.assertRaises(ValueError):
                build('BadTailFault',['758-narrow'],None,None,fault=fault)

    def test_trim_exact(self):
        from feature_trials import trim
        constants='%5072 = OpConstant %5 127\n%69 = OpConstant %5 0\n%95 = OpConstant %5 31\n%347 = OpConstant %5 7\n'
        body=''.join(f'''%{i}1 = OpExtInst %5 %153 SMax %20 %69
%{i}2 = OpExtInst %5 %153 SMin %{i}1 %5072
%{i}3 = OpBitwiseAnd %5 %{i}2 %5072
%{i}4 = OpShiftRightLogical %5 %{i}2 %95
%{i}5 = OpShiftLeftLogical %5 %{i}4 %347
%{i}6 = OpBitwiseOr %5 %{i}5 %{i}3
''' for i in range(100,116))
        self.assertEqual(trim(constants+body).count('OpCopyObject'),16)
        for bad in ('SMax','SMin','%95','%347','OpBitwiseOr'):
            with self.assertRaises(ValueError):
                trim(constants+body.replace(bad,'bad',1))

    def test_wave32_projection(self):
        # Label every byte by its origin. The two 16x16 results must
        # contain the same 80 signed products as the original 320 DOT4s.
        def transpose(a,b):
            remote=b[:16]+a[16:]
            return a[:16]+remote[:16],remote[16:]+b[16:]
        for tile in range(5):
            inputs=[[(lane,4*tile+w) for lane in range(32)] for w in range(4)]
            parts=[transpose(inputs[j],inputs[j+2]) for j in range(2)]
            for lane in range(32):
                row=lane%16
                half=lane//16
                for j in range(2):
                    addr=4*(4*tile+j)+(row+half*32)//4
                    self.assertEqual(4*addr+lane%4,16*(4*tile+2*half+j)+row)
                    for block in range(2):
                        self.assertEqual(parts[j][block][lane],(row+16*block,4*tile+2*half+j))
        for j in range(8):
            fragments=[[(16*i+lane%16,8*(lane//16)+j) for lane in range(32)] for i in range(2)]
            for half,vec in enumerate(transpose(*fragments)):
                self.assertEqual(vec,[(lane,8*half+j) for lane in range(32)])

    def test_narrow_bytes(self):
        # v_perm_b32 selects bytes 0..3 of src1, 4..7 of src0.
        for i in range(256):
            values=bytes((i,(i+17)%256,(i+101)%256,255-i))
            raw=bytes(b for v in values for b in (v,255-v))
            self.assertEqual(bytes(raw[k] for k in (0x06040200).to_bytes(4,'little')),values)

    def test_single_confirmation(self):
        from acceptance import primary
        with TemporaryDirectory(dir=Path(__file__).parent) as name:
            root=Path(name)
            a,b=root/'original',root/'repeat'
            for folder in (a,b):
                folder.mkdir()
                (folder/'runs.json').write_text(json.dumps([{'raw':folder.name}]))
            def run(keys,uncertain=(),host='host'):
                return ({'host':host,'loads':keys},{'readbacks_sha256':'abc'},
                        {k:{'fg_mean':{'repeatable_gain':k not in uncertain}} for k in keys})
            full=run(['idle','light','heavy','async'],['async'])
            with patch('acceptance.timed',return_value=full),self.assertRaises(ValueError):
                primary(a,'A','B')
            for invalid in (run(['light']),run(['async'],['async']),run(['async'],host='other')):
                with patch('acceptance.timed',side_effect=[full,invalid]),self.assertRaises(ValueError):
                    primary(a,'A','B',repeat=b)
            with patch('acceptance.timed',side_effect=[full,run(['async'])]):
                self.assertEqual(primary(a,'A','B',repeat=b),full[1])
            (b/'runs.json').write_bytes((a/'runs.json').read_bytes())
            with patch('acceptance.timed',side_effect=[full,run(['async'])]),self.assertRaises(ValueError):
                primary(a,'A','B',repeat=b)

    def test_study_guards(self):
        cfg={'variants':{'759':{'variant':'759-ultra'}}}
        self.assertEqual(trial_route(cfg)[-4:],['3440','1440','2293','960'])
        with self.assertRaises(ValueError):
            trial_route(dict(cfg,fault='copy'))
        cfg={'paired':True,'variants':{rid:{'variant':'test'} for rid in ['784','785','786']}}
        self.assertEqual(trial_route(cfg),['--expect','fused-785-pair'])
        del cfg['variants']['786']
        with self.assertRaises(ValueError):
            trial_route(cfg)
        with self.assertRaises(ValueError):
            build('Incomplete',['783-dual','758-dual'],None,None)
        cfg={'extents':[1920,3440],'variants':{'787':{'variant':'759-1080'},'788':{'variant':'759-ultra'}}}
        self.assertEqual(trial_route(cfg,3440)[1],'fused-788-plain')
        self.assertEqual(trial_route(cfg,1920)[1],'fused-787-plain')
        with self.assertRaises(ValueError):
            trial_route(cfg)
        del cfg['variants']['787']
        with self.assertRaises(ValueError):
            trial_route(cfg,3440)
        with self.assertRaises(ValueError):
            build('Incomplete',[],None,None,extents=[3440],fault='missing787')

    def test_projection_reconstruction(self):
        with TemporaryDirectory(dir=Path(__file__).parent) as name:
            root=Path(name)
            def row(c,d,j,n,value):
                return f'projection,64,1,{c},{d},{j},{n},'+str(value)*64+'\n'
            a=''.join(row(-1,-1,j,0,j) for j in range(4))
            (root/'check-A.txt').write_text(a)
            b=''.join(row(-1,-1,j,0,j if j<2 else 7) for j in range(4))
            b+=row(2,-1,2,30,2)+row(2,3,3,30,3)
            target=root/'check-B.txt'
            target.write_text(b)
            self.assertEqual(projections(root,[(64,1)])['omitted'],30)
            for bad in (b.replace('3'*64,'4'*64),b.replace('1'*64,'6'*64),b+b):
                target.write_text(bad)
                with self.assertRaises(ValueError):
                    projections(root,[(64,1)])

    def test_projected_pair(self):
        with TemporaryDirectory(dir=Path(__file__).parent) as name:
            root=Path(name)
            a,b=root/'check-A.txt',root/'check-B.txt'
            a.write_text('physical,64,1,0,783,240,68,1,3\nphysical,64,1,1,758,120,135,1,4\n')
            good='physical,64,1,0,784,240,68,1,2\nphysical,64,1,1,785,120,135,1,3\n'
            b.write_text(good)
            check(root,2,1,'physical','fused-785-pair',paired=True)
            for invalid in (good.replace('784','783'),good.replace('785','758'),good.replace('135','136')):
                b.write_text(invalid)
                with self.assertRaises(ValueError):
                    check(root,2,1,'physical','fused-785-pair',paired=True)
        with self.assertRaises(ValueError):
            decode_split('unexpected layout')
        for variant in ['783-omit1','758-omit2','644-octets','758-octets','783-sparse']:
            with self.assertRaises(ValueError):
                build('CannotBuild',[variant],None,None)

    def test_tile_coverage(self):
        for w,h,bw,bh in ((240,68,8,4),(120,135,8,3)):
            seen=set()
            for y in range(h):
                for x in range(w):
                    f=y%bh*w+x
                    seen.add((f//(bw*bh)*bw+f%bw,y//bh*bh+(f//bw)%bh))
            self.assertEqual(seen,{(x,y) for x in range(w) for y in range(h)})

    def test_signed_packed_interpolation(self):
        # Cover every bilinear numerator from 16*(-128) through 16*127,
        # opposite signs in adjacent fields, and all signed skip bytes.
        for lo in range(4081):
            hi=4080-lo
            n=lo|(hi<<16)
            packed=((n+15*((~n>>11)&0x10001))>>4)&0xff00ff
            a,b=int((lo-2048)/16),int((hi-2048)/16)
            self.assertEqual(packed,(a+128)|((b+128)<<16))
        for v in range(256):
            for skip in range(256):
                added=(v|((255-v)<<16))+(skip|((255-skip)<<16))
                self.assertEqual(added&65535,v+skip)
                self.assertEqual(added>>16,510-v-skip)

    def test_batch_strips(self):
        owners=[s*180+g*4+w for g in range(45) for s in range(3) for w in range(4)]
        self.assertEqual(sorted(owners),list(range(540)))
        for s in range(3):
            for group in range(45):
                first=2*(group*4+s*180)-1
                self.assertEqual(first,2*group*4-1+s*360)
                self.assertLessEqual(first+9,1080)

    def test_switch(self):
        pattern=[4,2,3,4,5,6,4,4]
        records=[['multiplier',str(i),str(pattern[i%8])] for i in range(72)]
        records.extend([kind,str(f),str(i),'b'*64] for f in [0,1,2,3,*range(64,72)]
                       for kind,count in [('pix',pattern[f%8]),('input',3)] for i in range(count))
        self.assertEqual(len(images(records,6,8,False,True)),81)
        with self.assertRaises(ValueError):
            images(records[1:],6,8,False,True)

    def test_halo(self):
        self.assertEqual(interval(0,8,540,'up'),(0,5))
        self.assertEqual(interval(16,32,540,'up'),(7,17))
        self.assertEqual(axis(960,480,16,'pool'),(1018,34))
        self.assertEqual(axis(540,540,540,'conv'),(540,540))

    def test_readback(self):
        records=[[kind,str(f),str(i),'a'*64] for f in [0,1,2,3,64]
                 for kind,count in [('pix',4),('input',3)] for i in range(count)]
        self.assertEqual(len(images(records,4,1,False)),35)
        for invalid in [records[:-1],records+records[:1],records[:-1]+[['input','64','2','0']]]:
            with self.assertRaises(ValueError):
                images(invalid,4,1,False)
        with self.assertRaises(ValueError):
            images(records,4,1,True)

    def test_metrics(self):
        data=[['rate','1000'],['cpurate','2000']]
        for f in range(65):
            data.append(['ticks',f,0,1,2,5,7,11,14,19,24])
            data.extend([['cpu',f,p,0,4] for p in (1,2,3)])
        v=metrics(data,4,1)
        self.assertEqual([v[k]['mean'] for k in ('first','later','fg','batch','cpu')],[3,9,12,24,6])
        submit=[['submit',f,p,100,102] for f in range(65) for p in (1,2,3)]
        self.assertEqual(metrics(data+submit,4,1)['submit']['mean'],3)
        with self.assertRaises(ValueError):
            metrics(data+submit[:-1],4,1)
        with self.assertRaises(ValueError):
            metrics(data[:-1],4,1)
        data[-4][-1]=10
        with self.assertRaises(ValueError):
            metrics(data,4,1)

    def test_crossover(self):
        trials=[]
        for i,arm in enumerate('AAAAABBABAAB'):
            val=4 if arm=='A' else 3
            m=dict(mean=val,p95=val)
            trials.append(dict(index=i,arm=arm,load='idle',fg=m,first=m,batch=m))
        def gain():
            return compare(trials)['idle']['fg_mean']['repeatable_gain']
        self.assertTrue(gain())
        trials[8]['fg']['mean']=5
        self.assertFalse(gain())
        trials[8]['fg']['mean']=3
        trials[0]['fg']['mean']=5
        self.assertFalse(gain())
        with self.assertRaises(ValueError):
            compare(trials[1:])

    def test_classification(self):
        data=[['ui','Full ACO: active (dedicated)']]
        log=('gfx1201 dispatch phase=1/1 mask=15 expected=15 nativeImages=true '
             'featureRecorded=true composeRecorded=true indirect=false unclassified=0 x')
        check_route(data,log,2)
        for broken in [log.replace('=0','=1'), log.replace('mask=15','mask=14'),
                       log+'\\n[error]',log.replace('indirect=false','indirect=true')]:
            with self.assertRaises(ValueError):
                check_route(data,log+'\n'+broken,2)
        with self.assertRaises(ValueError):
            check_route(data,log,2,True)
        check_route([['ui','ACO: network only']],'gfx1201',2,True)

    def test_trace(self):
        with TemporaryDirectory(dir=Path(__file__).parent) as name:
            root=Path(name)
            a,b=root/'check-A.txt',root/'check-B.txt'
            a.write_text('physical,64,1,0,681,40,45,1,2\nphysical,64,1,1,736,320,180,1,3\n')
            b.write_text('physical,64,1,0,759,80,90,1,1\n')
            check(root,2,1,'physical','fused-759-plain')
            with self.assertRaises(ValueError):
                check(root,2,1,'tail','fused-759-plain')
            with self.assertRaises(ValueError):
                check(root,2,1,'physical',None)
            with self.assertRaises(ValueError):
                read(a,3,1)
            b.write_text('physical,64,1,0,999,80,90,1,1\n')
            with self.assertRaises(ValueError):
                read(b,2,1)
            with self.assertRaises(ValueError):
                rows(b)

    def test_matrix(self):
        names=[name for name,*_ in cases()]
        self.assertEqual(len(names),len(set(names)))
        self.assertEqual(len(names),40)

    def test_multiplier_routes(self):
        qhd=[2560,1440,1706,960]
        uhd=[3840,2160,2560,1440]
        for n in range(2,7):
            self.assertEqual(expected_path(qhd,n,24,[],True),'fused-759-plain')
            self.assertEqual(expected_path(uhd,n,24,[],True),'fused-758-plain' if n==2 else 'fused-785-pair')
            fallback='fused-759-plain' if n==4 else 'fused=false'
            self.assertEqual(expected_path(qhd,n,24,[],False),fallback)
            for flag in ('custom_time','unshared'):
                self.assertEqual(expected_path(qhd,n,24,[flag],True),fallback)
            for flag in ('jitter','hud','forward'):
                self.assertEqual(expected_path(qhd,n,24,[flag],True),'fused=false')
            self.assertEqual(expected_path([2560,1440,1707,961],n,24,[],True),'fused=false')
            self.assertIsNone(expected_path(uhd,n,28,[],True))


if __name__=='__main__':
    unittest.main()
