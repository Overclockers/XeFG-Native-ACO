"""Run without GPU, native DLLs or the external fixture."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from profile_check import read, check
from replay import images, metrics, compare, check_route, rows
from matrix import cases


class ReplayTests(unittest.TestCase):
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
