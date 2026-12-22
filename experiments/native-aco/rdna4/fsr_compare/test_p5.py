"""Offline tests for route evidence, presentation and reversible configuration."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import p5_yysls as ab

RAW=b"""[FrameGen]
Enabled = true
FGInput = NvngxFG ; comment
FGOutput = auto
FGNvngxReplacement = dlssg-to-xefg
[DLSSG]
OverrideInterpolationCount = 3
[FlipMeter]
InterpolationCount = 3
[Framerate]
FramerateLimit = 153.000000
[Plugin.dlssg-to-xefg]
FsrFieldsMfg = true
UiInterpolation = true
[Other]
FGOutput = test
""".replace(b'\n',b'\r\n')


class TestSwitch(unittest.TestCase):
    @patch('p5_yysls.game_pid',return_value=None)
    def test_switch(self,pid):
        with TemporaryDirectory() as d:
            root=Path(d)
            for path in (ab.DLL,'dxgi.dll','yysls.exe'):
                (root/path).parent.mkdir(exist_ok=True,parents=True)
                (root/path).touch()
            ini=root/'OptiScaler.ini'
            data=b'\xef\xbb\xbf'+RAW+b'; \xe4\xb8\xad\xe6\x96\x87'
            ini.write_bytes(data)
            ab.switch(root,'B')
            self.assertEqual(ini.read_bytes(),data.replace(b'NvngxFG',b'DLSSG').replace(b'= auto',b'= FlipMeter'))
            self.assertEqual(next(root.glob('*.bak-fields-A-*')).read_bytes(),data)
            ab.switch(root,'A')
            self.assertEqual(ini.read_bytes(),data)
            pid.return_value=3
            with self.assertRaises(ValueError):
                ab.switch(root,'B')
            self.assertEqual(ini.read_bytes(),data)

    def test_reject_profile_mismatch(self):
        for bad in [RAW.replace(b'153',b'120'),RAW.replace(b'NvngxFG',b'other'),
                    RAW.replace(b'FGInput',b'FGInput=test\r\nFGInput')]:
            with self.assertRaises(ValueError):
                ab.settings(bad,'B')

    def test_uncapped_and_restore(self):
        _,b=ab.settings(RAW,'B',0)
        self.assertEqual(ab.settings(b)[0],'B')
        self.assertEqual(ab.settings(b,read_limit=True),0)
        self.assertIn(b'FramerateLimit = 0.000000',b)
        self.assertEqual(ab.settings(b,'B',153)[1],ab.settings(RAW,'B')[1])
        self.assertEqual(ab.settings(b,'A',153)[1],RAW)
        with self.assertRaises(ValueError):
            ab.settings(RAW.replace(b'FramerateLimit',b'Missing'),'B',0)

    def test_uncapped_meter(self):
        data=dict(ini='B',input='DLSSG',output='FlipMeter',chain_created=True,frame_index_4x=True,
                  last_generation='Fields 4x',configured_fps=0,last_limit_us='0')
        self.assertTrue(ab.matches_profile(data))
        self.assertFalse(ab.matches_profile(dict(data,last_limit_us='26144')))
        self.assertFalse(ab.matches_profile(dict(data,frame_index_4x=False)))

    def test_latest_activity(self):
        msg='FSR Fields P3 | 4x | id 838 | reset false | captured true | phase count 3'
        proxy='FlipMeterSwapChain::ApplyConfig Flip meter mode: 1, generated frames: 3, flags: 2, pacer: 0, status: 0, result: 0'
        self.assertEqual(ab.evidence(proxy,msg)['last_generation'],'Fields 4x')
        self.assertTrue(ab.evidence(proxy,msg)['frame_index_4x'])
        self.assertFalse(ab.evidence(proxy+'\n'+proxy.replace('mode: 1','mode: 0'),msg)['frame_index_4x'])
        self.assertFalse(ab.evidence('Driver reports SetFlipConfig V2 support',msg)['frame_index_4x'])
        for s in ['Creating XeFG context','FSR Fields P3 | XeFG fallback','FSR Fields P3 | selected by menu XeFG',
                  'FSR Fields P3 | 2x | id 1 | reset false | captured false']:
            self.assertNotEqual(ab.evidence(proxy,msg+'\n'+s)['last_generation'],'Fields 4x')

    def test_missing_samples_break_jitter_pairs(self):
        rows=[dict(ProcessID='7',SwapChainAddress='1',PresentMode='hardware',DisplayedTime=t)
              for t in ['6']*60+['NA']+['8']*60]
        summary=ab.summarize(rows,7)
        self.assertEqual((summary['missing'],summary['jitter_ms']),(1,0))
        with self.assertRaises(ValueError):
            ab.summarize(rows,8)
