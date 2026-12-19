"""Run without GPU, native DLLs or the external fixture."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from profile_check import read, check, projections
from replay import images, metrics, compare, check_route, rows
from matrix import cases
from fusion_cost import axis, interval
from projection import decode_split
from candidate import build


class ReplayTests(unittest.TestCase):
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


if __name__=='__main__':
    unittest.main()
