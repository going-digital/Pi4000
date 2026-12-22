# SPDX-License-Identifier: MIT
import csv
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from PIL import Image
from denise000 import dots, edges, verify


class Denise(unittest.TestCase):
    def test_plane_transition(self):
        cyan, blue, red = (0,255,255), (68,68,255), (255,51,51)
        self.assertEqual(dots(1,5)[30],cyan)
        self.assertEqual(dots(1,6)[0],blue)
        self.assertEqual(dots(3,6)[0],cyan)
        self.assertEqual(dots(2,14)[0],red)
        self.assertEqual(dots(4,14)[0],(0,0,0))

    def test_missed_window(self):
        right,left = edges('diwtim3b')
        self.assertEqual(right[6:8],[563,783])
        self.assertEqual(left[6:8],[82,-1])

    def test_reject_corruption(self):
        with TemporaryDirectory() as tmp:
            args = SimpleNamespace(out=Path(tmp))
            name = 'bpl0dat1'
            image = Image.new('RGB',(800,572))
            with (args.out/(name+'.csv')).open('w') as stream:
                writer = csv.writer(stream)
                writer.writerow(['op','data','vpos','hpos'])
                for i in range(15):
                    writer.writerow(['D3','0110',66+2*i,78])
                    for x,pixel in enumerate(dots(1,i)):
                        image.putpixel((154+x,80+4*i),pixel)
            row = dict(field=dict(grants={}))
            image.save(args.out/(name+'.ppm'))
            verify(args,name,row)
            image.putpixel((154,104),(0,0,0))
            image.save(args.out/(name+'.ppm'))
            with self.assertRaisesRegex(ValueError,'v=78 x=154'):
                verify(args,name,row)
