"""Negative tests for V2-specific audit and performance gates."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from profile_check import copies
from v2_confirm import decision
from v2_safety import Oracle,Pair
from v2_extents import breakdown
from v2_dependencies import influence
from v2_multipliers import FULL, qualify, unresolved
import numpy as np


class V2(unittest.TestCase):
    def test_multiplier_qualification(self):
        def group(gain=True,loss=False):
            return dict(fg_mean=dict(repeatable_gain=gain,repeatable_loss=False,mean=.01),
                        batch_p95=dict(repeatable_gain=False,repeatable_loss=loss))
        first={load:group() for load in FULL}
        self.assertEqual(qualify(first,{},{})['verdict'],'pass')
        with self.assertRaises(ValueError):
            unresolved({'idle':group()})
        first['async']=group(False)
        self.assertEqual(unresolved(first),['async'])
        with self.assertRaises(ValueError):
            qualify(first,{},{})
        with self.assertRaises(ValueError):
            qualify(first,{'async':group(),'idle':group()},{})
        self.assertEqual(qualify(first,{'async':group(False)},{})['verdict'],'uncertain')
        self.assertEqual(qualify(first,{'async':group()},{})['verdict'],'pass')
        self.assertEqual(qualify(first,{'async':group()},{'pan':group(loss=True)})['verdict'],'regression')
        first['heavy']=group(loss=True)
        self.assertEqual(unresolved(first),[])
        self.assertEqual(qualify(first,{},{})['verdict'],'regression')

    def test_extent_timestamps(self):
        for n in range(2,7):
            ticks=list(range(2*n+1))
            data=[['rate','1000']]+[['ticks',str(i),*map(str,ticks)] for i in range(66)]
            record=dict(fg=dict(mean=n-1),batch=dict(mean=2*n))
            parts,slow=breakdown(data,n,record)
            self.assertEqual(parts['gaps']['mean'],n-1)
            self.assertEqual(parts['join']['mean'],1)
            self.assertEqual(parts['phase'+str(n-1)]['mean'],1)
            self.assertEqual(slow['batch'],2*n)
            with self.assertRaises(ValueError):
                breakdown(data,n,dict(record,fg=dict(mean=n)))
            data[-1].pop()
            with self.assertRaises(ValueError):
                breakdown(data,n,record)

    def test_quad_records(self):
        with TemporaryDirectory(dir=Path.cwd()) as d:
            folder=Path(d)
            output=folder/'check-B.txt'
            def check(case,rows):
                output.write_text(''.join('v2copies,'+r+'\n' for r in rows))
                return copies(folder,[(64,1),(64,2)],case)
            first='64,1,4,8,0'
            last='64,2,4,8,0'
            self.assertEqual(check('E74',[first,last])['B_from_A'],8)
            for bad in ([first],[last,first],[first,first],[first,'64,2,3,8,0'],
                        [first,'64,2,4,8,4'],[first,'64,2,4,8294404,0']):
                with self.assertRaises(ValueError):
                    check('E74',bad)
            for cam in ('0','8294400','-4','1'):
                with self.assertRaises(ValueError):
                    check('E75',['64,1,0,8,0','64,2,0,8,'+cam])
            self.assertEqual(check('E75',['64,1,0,8,0','64,2,0,8,4'])['D_from_camera'],4)

    def test_study_gate(self):
        def metric(d,loss=False):
            return dict(fg_mean=dict(control=1,saved=d,repeatable_loss=False),batch_p95=dict(repeatable_loss=loss))
        load=metric([2,2,3,0])
        self.assertEqual(decision(dict(idle=load,other=metric([0]*4))),'confirm')
        self.assertEqual(decision(dict(idle=metric([1,1,4,4]))),'uncertain')
        self.assertEqual(decision(dict(idle=load,other=metric([0]*4,True))),'regression')

    def test_odd_upsample(self):
        for h,w in ((1,1),(3,5),(4,6),(5,8)):
            for y in range((h+1)//2):
                for x in range((w+1)//2):
                    low=np.zeros(((h+1)//2,(w+1)//2),bool)
                    low[y,x]=True
                    ref=np.zeros((h,w),bool)
                    for v in range(h):
                        for u in range(w):
                            ref[v,u]=any(abs(2*xx-1-4*x)<4 and abs(2*yy-1-4*y)<4
                                         for yy in range(max(0,v-1),min(h,v+2))
                                         for xx in range(max(0,u-1),min(w,u+2)))
                    self.assertTrue(np.array_equal(ref,influence(low,np.zeros_like(ref),h,w)))

    def test_phase_order(self):
        a=Pair()
        cache=Oracle()
        self.assertEqual([cache.accept(a,i,i/4) for i in (1,2,3,2)],
                         ['produce','consume','consume','uncached'])
        self.assertEqual(cache.accept(a,1,.25),'produce')
        self.assertEqual(cache.accept(Pair(source_generation=2),2,.5),'uncached')
        self.assertEqual(cache.accept(a,3,.75),'uncached')


if __name__=='__main__':
    unittest.main()
