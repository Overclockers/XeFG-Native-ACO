"""Offline routing tests, no device or SDK required."""
import unittest
from fusion import ARMS, arms, order


class Routing(unittest.TestCase):
    def test_native_2x(self):
        for route in ('hybrid','fusion'):
            self.assertEqual(arms(2,route),['amd'])
            self.assertEqual(list(order(2,route)),[['amd']]*4)
            self.assertEqual(ARMS['amd'],('fsr',False))

    def test_projection_only_above_2x(self):
        for n in range(3,7):
            self.assertEqual(arms(n,'hybrid'),['fsr-x'])
            self.assertEqual(list(order(n,'hybrid')),[['fsr-x']]*4)
            self.assertEqual(ARMS['fsr-x'],('fsr',True))

    def test_comparison_rotation(self):
        for n in range(3,7):
            expected={'full','fsr-x','xe-x','dual'}
            runs=list(order(n,'fusion'))
            self.assertEqual(len(runs),4)
            for seq in runs+list(zip(*runs)):
                self.assertEqual(set(seq),expected)

    def test_bad_multiplier(self):
        for n in (1,7):
            with self.assertRaises(ValueError):
                arms(n,'hybrid')


if __name__=='__main__':
    unittest.main()
