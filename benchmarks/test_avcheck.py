import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np

import avcheck


class Analysis(unittest.TestCase):
    def setUp(self):
        self.frames = np.zeros((500, 7))
        self.frames[:, 0] = np.arange(500)
        self.frames[:, 1] = 120
        self.samples = np.random.default_rng(1).normal(0, .05, (441000, 2))

    def test_hold_gap_and_dc(self):
        self.samples[44100:88200] = 0
        self.samples[352800:] = [.08, -.07]
        m = avcheck.measure(self.frames, self.samples)
        self.assertEqual(m['audio_window'], [0, 8])
        self.assertEqual(m['gaps'], [[1, 2]])
        self.assertEqual(m['still_with_audio'], [[0, 10]])
        self.assertFalse(m['dark'])

    def test_missing_frame(self):
        with self.assertRaises(ValueError):
            avcheck.measure(self.frames[1:], self.samples)

    def test_sample_rates_and_repeated_music(self):
        rng = np.random.default_rng(4)
        tones = rng.choice([100, 400, 1000, 1400, 2400], size=800)
        def track(rate):
            phases = 2*np.pi*np.arange(rate//20)/rate
            return avcheck.features(np.sin(tones[:, None]*phases).ravel(), rate)
        hits = avcheck.anchors(track(44100), track(8000))
        self.assertEqual([b-a for a,b,_ in hits], [0]*4)
        ref = track(8000)
        self.assertFalse(avcheck.anchors(ref, np.vstack((ref, ref))))

    def test_sound_alignment(self):
        ref = np.random.default_rng(2).normal(size=(500, 14))
        hits = avcheck.anchors(ref[27:427], ref)
        self.assertEqual([b for a,b,c in hits], [6.35, 16.35])
        self.assertFalse(avcheck.anchors(ref, ref*0))

    def test_cue_offset(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            (out/'frames').mkdir()
            frames = np.random.default_rng(7).integers(0, 256, (100, 24, 32), dtype='u1')
            frames.tofile(out/'ref.gray')
            np.zeros(80000, dtype='<i2').tofile(out/'ref.pcm')
            im = avcheck.Image.new('L', (256, 192))
            im.paste(avcheck.Image.fromarray(frames[54]).resize((246, 144)), (5, 24))
            im.save(out/'frames/000250.jpg')
            with patch.object(avcheck, 'audio', return_value=self.samples), \
                    patch.object(avcheck, 'anchors', return_value=[(5, 5, 1)]):
                m = avcheck.compare(out, out/'ref.pcm', out/'ref.gray')
            self.assertAlmostEqual(m['visual_cues'][0][3], .39)

    def test_timing(self):
        cues = [[i, i, i, 0, .98] for i in range(60)]
        self.assertIn('insufficient', avcheck.summarize(cues[:9])['timing'])
        self.assertEqual(avcheck.summarize(cues)['late_minus_early_seconds'], 0)
        for cue in cues[40:]:
            cue[3] = -.4
        self.assertEqual(avcheck.summarize(cues)['timing'], 'review offset or drift')

    def test_completion(self):
        with tempfile.TemporaryDirectory() as d, patch.object(avcheck, 'audio', return_value=self.samples):
            out = Path(d)
            np.savetxt(out/'visual.csv', self.frames, delimiter=',', header='columns')
            markers = ['pb-start-star-1']
            self.assertEqual(avcheck.analyse(out, 'star', markers)['status'], 'no return')
            markers.append('pb-end-star-1')
            self.assertEqual(avcheck.analyse(out, 'star', markers)['status'], 'returned')
            markers.append('pb-fail-star-1')
            self.assertEqual(avcheck.analyse(out, 'star', markers)['status'], 'launcher failure')
            self.assertEqual(avcheck.analyse(out, 'state', [])['status'], 'disk ending needs review')
            self.samples[:] = 0
            self.samples[100] = .5  # an isolated drive click
            self.assertEqual(avcheck.analyse(out, 'state', [])['status'], 'invalid capture')


if __name__ == '__main__':
    unittest.main()
