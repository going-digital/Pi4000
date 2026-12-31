# SPDX-License-Identifier: MIT
import hashlib
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

import vamiga000 as suite


class Discovery(unittest.TestCase):
    def test_labels(self):
        cases = suite.inventory(['a/foo.adf', 'b/foo.adf', 'a/typo_A500_ECS.jpeg',
                                 'a/foo_A500_ECS_68010.JPG','b/foo_A500_OCS5.JPG',
                                 'c/only_A500_ECS.JPG','b/foo_A1200.JPG'])
        self.assertEqual(set(cases),{'a','b'})
        self.assertEqual(cases['a']['ecs'],['a/typo_A500_ECS.jpeg'])
        self.assertEqual(cases['b']['ocs'],['b/foo_A500_OCS5.JPG'])
        self.assertNotIn('ecs',cases['b'])

    def test_input_integrity(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = dict(files={'test':hashlib.sha1(b'blob 1\0x').hexdigest()})
            (root/'test').write_bytes(b'x')
            suite.check(root,manifest,False)
            (root/'test').write_bytes(b'y')
            with self.assertRaises(ValueError):
                suite.check(root,manifest,False)


class Decode(unittest.TestCase):
    def setUp(self):
        from PIL import Image
        self.im = Image.new('RGB',(800,600))

    def test_beam(self):
        for i in range(17):
            y = 80+i*17
            self.im.paste('red',(0,y,800,y+2))
            if i in (0,13,15):
                self.im.paste('white',(0,y+2,800,y+17))
        self.assertEqual(suite.bars(self.im),0x8005)
        self.im.paste('grey',(0,82,800,97))
        with self.assertRaises(ValueError):
            suite.bars(self.im)
        with self.assertRaises(ValueError):
            suite.bars(self.im.crop((0,0,800,200)))

    def test_verdict(self):
        with self.assertRaises(ValueError):
            suite.verdict(self.im)
        for colour in ('green','red'):
            self.im.paste(colour,(0,0,800,600))
            with self.assertRaises(ValueError):
                suite.verdict(self.im)
            for i in range(22):
                y = 90+16*i
                self.im.paste('lime',(445,y,590,y+10))
            self.assertEqual(suite.verdict(self.im),colour)

    def test_chart(self):
        with self.assertRaises(ValueError):
            suite.ipl_marks(self.im)
        for i in range(9):
            y=110+i*35
            self.im.paste('blue',(80,y,200,y+20))
            if i%2:
                self.im.paste('yellow',(530,y,565,y+8))
        self.assertEqual(suite.ipl_marks(self.im),[i%2 for i in range(9)])

    def test_sloping_ipl_photo(self):
        for i in range(9):
            y = 110+i*33
            for row in range(y,y+21,4):
                self.im.paste('blue',(80,row,200,row+1))
            if i < 5:
                self.im.paste('yellow',(530,y+25,565,y+26))
        self.assertEqual(suite.ipl_marks(self.im),[1]*5+[0]*4)
