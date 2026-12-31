# SPDX-License-Identifier: MIT
import unittest
from PIL import Image, ImageChops, ImageDraw
import visual000


class VisualTests(unittest.TestCase):
    def test_word(self):
        image = Image.new('RGB',(800,600))
        pen = ImageDraw.Draw(image)
        for i in range(17):
            y = 70+17*i
            pen.rectangle((0,y,799,y+1),'red')
            if i<16:
                level = 204 if 0x5a3c & (0x8000>>i) else 51
                pen.rectangle((0,y+2,799,y+16),(level,)*3)
        self.assertEqual(visual000.register_word(image),'5a3c')
        for colour in ('white','grey'):
            bad = image.copy()
            ImageDraw.Draw(bad).rectangle((300,73,340,85),colour)
            with self.assertRaises(ValueError):
                visual000.register_word(bad)
        dim = image.copy()
        ImageDraw.Draw(dim).rectangle((300,73,340,85),(115,)*3)
        self.assertEqual(visual000.register_word(dim),'5a3c')
        ImageDraw.Draw(dim).rectangle((380,73,420,85),(115,)*3)
        with self.assertRaises(ValueError):
            visual000.register_word(dim)
        pen.rectangle((0,70,799,71),'black')
        with self.assertRaises(ValueError):
            visual000.register_word(image)

    def test_pulses(self):
        image = Image.new('RGB',(800,600))
        pen = ImageDraw.Draw(image)
        for i in range(9):
            y = 110+35*i
            pen.rectangle((80,y,200,y+20),'blue')
            if i%2:
                pen.rectangle((620,y,652,y+10),'yellow')
        self.assertEqual(visual000.broad_ipl(image),[0,1,0,1,0,1,0,1,0])
        pen.rectangle((615,110,625,114),'yellow')
        with self.assertRaises(ValueError):
            visual000.broad_ipl(image)

    def test_copper(self):
        image = Image.new('RGB',(80,120))
        pen = ImageDraw.Draw(image)
        pen.rectangle((0,3,79,9),'white')
        self.assertEqual(visual000.halt_bands(image),[True,False])
        pen.rectangle((0,40,79,74),'yellow')
        self.assertEqual(visual000.copper_band(image),['RG',40,74])
        with self.assertRaises(ValueError):
            visual000.halt_bands(image)
        pen.rectangle((0,90,79,100),'lime')
        with self.assertRaises(ValueError):
            visual000.copper_band(image)

    def test_vertical_blank_byte(self):
        image = Image.new('RGB',(160,600))
        pen = ImageDraw.Draw(image)
        for i in range(9):
            y = 180+17*i
            pen.line((0,y,159,y),'red')
            if i<8:
                level = 204 if 0x27 & (0x80>>i) else 51
                pen.rectangle((0,y+1,159,y+16),(level,)*3)
        pen.line((0,60,159,60),'red')
        self.assertEqual(visual000.register_word(image,8),'27')
        with self.assertRaises(ValueError):
            visual000.register_word(image)

    def test_cross(self):
        for rows,label in ((2,'same line'),(36,'after wrap'),(120,'white to end')):
            image = Image.new('RGB',(160,600))
            pen = ImageDraw.Draw(image)
            pen.rectangle((0,480,159,599),'magenta')
            pen.rectangle((0,480,159,479+rows),'white')
            self.assertEqual(visual000.copper_cross(image),label)
        pen.rectangle((0,510,60,599),'magenta')
        with self.assertRaises(ValueError):
            visual000.copper_cross(image)
        for colour in ('red','green'):
            pen.rectangle((0,480,159,599),colour if colour=='red' else 'lime')
            self.assertEqual(visual000.copper_steal(image),colour)
        with self.assertRaises(ValueError):
            visual000.copper_steal(Image.new('RGB',(160,600),'white'))

    def test_diwh(self):
        image = Image.new('RGB',(240,1200))
        pen = ImageDraw.Draw(image)
        for row in (64,96):
            pen.rectangle((0,4*row,239,4*row+2),'red')
        for row in (83,85,103):
            pen.rectangle((50,4*row,100,4*row+2),'yellow')
        pen.rectangle((170,264,200,266),'white')
        self.assertEqual(visual000.diwh_minmax(image),dict(left=[83,85,103],right=[66]))
        pen.rectangle((0,384,239,386),'black')
        with self.assertRaises(ValueError):
            visual000.diwh_minmax(image)

    def test_alignment(self):
        blank = Image.new('RGB',(800,600))
        guest = blank.copy()
        pen = ImageDraw.Draw(guest)
        for i,c in enumerate(('red','blue','lime','yellow','magenta')):
            pen.rectangle((130+i*85,100+i*60,640-i*20,140+i*60),c)
        for photo in (guest,ImageChops.offset(guest,20,10)):
            result = visual000.compare(photo,guest)
            self.assertEqual(result['layout'],'similar')
            self.assertEqual(result['status'],'measured')
        for photo in (ImageChops.offset(guest,200,150),guest.convert('L')):
            self.assertNotEqual(visual000.compare(photo,guest)['layout'],'similar')
        for photo in (guest,blank):
            self.assertEqual(visual000.compare(photo,blank)['status'],'review')
