# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))

from agc import ipa_unit_agc_c, fatal_error  # noqa: E402
from common import dict_object  # noqa: E402


def _agc(slow_shutter):
    return {
        'exposure': {'frame_delay': 2, 'adjust_delay': 0},
        'gain': {'min_step': 0.0001, 'frame_delay': 2},
        'anti_flicker': {'mode': 'part', 'ac_freq': 50},
        'f_n0': 1,
        'luma_adjust': {
            'target_low': 50,
            'target_high': 150,
            'target': 100,
            'low_threshold': 30,
            'low_regions': 10,
            'high_threshold': 220,
            'high_regions': 10,
            'weight': [1] * 25,
        },
        'mode': 'high_light_priority',
        'slow_shutter': slow_shutter,
    }


def _gen(slow_shutter):
    return ipa_unit_agc_c(dict_object(_agc(slow_shutter)), 'agc', 'agc').get_text()


class TestAgcSlowShutterCodegen(unittest.TestCase):
    def test_reject_non_positive_gain_exit(self):
        with self.assertRaises(fatal_error):
            _gen({
                'enable': True,
                'low_fps': 20,
                'gain_enter': 4.0,
                'gain_exit': 0,
                'debounce_frames': 2,
            })

    def test_reject_debounce_above_uint8(self):
        with self.assertRaises(fatal_error):
            _gen({
                'enable': True,
                'low_fps': 20,
                'gain_enter': 4.0,
                'gain_exit': 2.0,
                'debounce_frames': 256,
            })

    def test_accept_debounce_bounds(self):
        for frames in (1, 255):
            text = _gen({
                'enable': True,
                'low_fps': 20,
                'gain_enter': 4.0,
                'gain_exit': 2.0,
                'debounce_frames': frames,
            })
            self.assertIn(f'.debounce_frames = {frames}', text)
            self.assertIn('.gain_exit = 2.0f', text)


if __name__ == '__main__':
    unittest.main()
