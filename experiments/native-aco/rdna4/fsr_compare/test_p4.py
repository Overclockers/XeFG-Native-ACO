"""Offline audit tests. No window, hardware or trace files required."""
import csv
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from p4_report import analyze, audit_meter, stats


class MeterTests(unittest.TestCase):
    def setUp(self):
        self.log=[['caps',1,5,0],['meterOn',1,1,3,0,0,0],['meterOff',1,0,0]]
        for f in (66,67):
            for k in range(1,5):
                self.log.append(['meter',f,k,4-k,2 if f==66 else 0,0,0])

    def audit(self):
        return audit_meter(self.log,'SI',2,4,64)

    def test_only_first_discontinuity_can_be_rejected(self):
        self.assertEqual(self.audit(),{})
        self.log[3][-2:]=[0x80004005,11]
        self.assertEqual(self.audit(),{1:1})
        self.log[4][-2:]=[0x80004005,11]
        with self.assertRaisesRegex(ValueError,'outside priming'):
            self.audit()

    def test_wrong_frames_left(self):
        self.log[-1][3]=1
        with self.assertRaisesRegex(ValueError,'phase sequence'):
            self.audit()

    def test_failed_disable(self):
        self.log[2][-1]=11
        with self.assertRaisesRegex(ValueError,'shutdown'):
            self.audit()

    def test_jitter(self):
        self.assertEqual(stats([4,8,8])['jitter'],2)
        for invalid in (0,float('nan'),float('inf')):
            with self.assertRaises(ValueError):
                stats([6,invalid])


class TraceTests(unittest.TestCase):
    def test_steady_window(self):
        with TemporaryDirectory() as tmp:
            root=Path(tmp)
            (root/'variant.txt').write_text('owned')
            host=[['plan','S',8,4,42],['presentMode','window',153,10000],
                  ['display',3840,2160,160,153,153],['active','f600000001000002','4.0.2'],
                  ['config',3840,2160,2560,1440,4],['block',0,'S',0],
                  ['scene','walk'],['experiment',1,0],['fields',1]]
            host.extend(['present',64+i//4,1+i%4,65*i,65*i,65*i+2,0,0] for i in range(32))
            with (root/'host-only.csv').open('w',newline='') as f:
                csv.writer(f).writerows([['adapter=1002:7550 test'],*host,['DONE']])
            trace=[['ProcessID','SwapChainAddress','CPUStartQPC','PresentMode','SyncInterval',
                    'AllowsTearing','PresentRuntime','DisplayedTime']]
            trace.extend([42,'chain',65*i+2,'Hardware: Independent Flip',0,1,'DXGI',6.5]
                         for i in range(32))

            def read():
                with (root/'display.csv').open('w',newline='') as f:
                    csv.writer(f).writerows(trace)
                return analyze(root)

            trace[1][-1]='NA'  # Startup is outside the predeclared window.
            self.assertEqual(read()[0][0]['count'],19)
            trace[10][-1]='NA'
            with self.assertRaisesRegex(ValueError,'undisplayed'):
                read()
            trace[10][-1]=6.5
            trace[10][2]=trace[9][2]
            with self.assertRaisesRegex(ValueError,'duplicate'):
                read()
            trace.pop(10)
            with self.assertRaisesRegex(ValueError,'coverage'):
                read()
