# SPDX-License-Identifier: MIT
import unittest

from PIL import Image
from sprites000 import guest_word, photo_word


class Sprites(unittest.TestCase):
    def test_photo(self):
        for word,top,pitch in ((0x8000,96,11),(0x840b,127,11),(0xffff,106,11)):
            image = Image.new('RGB',(256,384))
            for i in range(16):
                y = top+i*pitch
                grey = 204 if word & (0x8000>>i) else 51
                image.paste((255,0,0),(0,y,256,y+2))
                image.paste((grey,)*3,(0,y+2,256,y+pitch))
            self.assertEqual(photo_word(image),word)

    def test_missing_separators(self):
        with self.assertRaises(ValueError):
            photo_word(Image.new('RGB',(256,384),'white'))

    def test_guest(self):
        image = Image.new('RGB',(800,572),(51,51,51))
        for i in (0,5,15):
            image.putpixel((400,148+16*i),(204,204,204))
        self.assertEqual(guest_word(image),0x8401)
        image.putpixel((400,148),(255,0,0))
        with self.assertRaises(ValueError):
            guest_word(image)
