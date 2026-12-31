# SPDX-License-Identifier: MIT
import gzip
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from PIL import Image

import corpus000 as corpus
import vamiga000


class Corpus(unittest.TestCase):
    def test_pinned_profiles(self):
        m = json.loads(corpus.MANIFEST.read_text())
        profiles = corpus.jobs(m)
        self.assertEqual(m['revision'],json.loads(vamiga000.BASE.read_text())['revision'])
        self.assertEqual(len(set(j['disk'] for j in profiles.values())),1520)
        self.assertEqual(len(profiles),1879)
        self.assertEqual(sum(len(j['photos']) for j in profiles.values()),1886)
        self.assertEqual(len(corpus.jobs(m,['CPU/IPL'])),194)
        with self.assertRaises(ValueError):
            corpus.jobs(m,['absent'])

    def test_exact_profiles(self):
        m = json.loads(corpus.MANIFEST.read_text())
        labels = ['ecs/CPU/IPL/ADD/ADDA1l','ecs/CIA/TOD/tod/tod3']
        self.assertEqual(list(corpus.jobs(m,labels=labels)),labels)
        with self.assertRaises(ValueError):
            corpus.jobs(m,['CPU/IPL'],labels)
        with self.assertRaises(ValueError):
            corpus.jobs(m,labels=labels+['missing'])

    def test_duplicated_names_and_multiple_photos(self):
        m = {'files':['one/a.adf','two/a.adf','one/a_A500_OCS.JPG',
                      'one/b_A500_OCS.JPG','two/a_A500_ECS.JPG']}
        rows = corpus.jobs(m)
        self.assertEqual(set(rows),{'ocs/one','ecs/two'})
        self.assertEqual(len(rows['ocs/one']['photos']),2)

    def test_blob_check(self):
        data = b'a test disk'
        digest = hashlib.sha1(b'blob 11\0'+data).hexdigest()
        m = dict(revision='pinned',files={'a b.adf':digest})
        with TemporaryDirectory() as tmp:
            args = SimpleNamespace(cache=Path(tmp),fetch=True)
            with patch('corpus000.urllib.request.urlopen') as get:
                get.return_value.__enter__.return_value.read.return_value = data
                self.assertEqual(corpus.read_blob(args,m,'a b.adf'),data)
                self.assertIn('a%20b.adf',get.call_args.args[0])
            args.fetch = False
            self.assertEqual(corpus.read_blob(args,m,'a b.adf'),data)
            (args.cache/digest).write_bytes(gzip.compress(b'wrong'))
            with self.assertRaises(ValueError):
                corpus.read_blob(args,m,'a b.adf')

    def test_ipl_orange_is_not_yellow(self):
        image = Image.new('RGB',(800,600))
        for i in range(9):
            y = 100+i*40
            image.paste('blue',(90,y,200,y+20))
            image.paste((254,111,49),(520,y,580,y+20))
        self.assertEqual(vamiga000.ipl_marks(image),[0]*9)
        image.paste('yellow',(520,100,570,120))
        self.assertEqual(vamiga000.ipl_marks(image),[1]+[0]*8)

    def test_timing_ruler_and_bands(self):
        image = Image.new('RGB',(800,572))
        for i in range(7):
            y = 110+i*32
            image.paste('blue',(88,y,288,y+10))
        with self.assertRaises(ValueError):
            corpus.blue_widths(image)
        for i in range(16):
            x = 120+i*32
            image.paste('white',(x,104,x+16,106))
        self.assertEqual(corpus.blue_widths(image),[50]*7)

    def test_alarm_and_counter(self):
        image = Image.new('RGB',(80,320))
        with self.assertRaises(ValueError):
            corpus.tod_bands(image)
        with self.assertRaises(ValueError):
            corpus.background(image)
        for i in range(12):
            y = 70+i*9
            image.paste('yellow' if i%2 else 'blue',(0,y,80,y+8))
        self.assertEqual(corpus.tod_bands(image),'BY'*6)
        image.paste('red',(0,60,80,80))
        self.assertEqual(corpus.background(image),'red')

    def test_beam_write_still_requires_refresh(self):
        with TemporaryDirectory() as tmp:
            path = Path(tmp)/'image'
            path.write_bytes(b'frame')
            # One 312-line PAL field, one clock into the next line.
            clocks = 312*227+1
            log = ('agnus=8371 strap=PAL chip=524288 slow=0 denise=8362\n'
                   f'irq3=1 waits=1 cck={clocks} slots {clocks-1252} 1248 1 1 0 0 1 0 1')
            with self.assertRaisesRegex(ValueError,'field duration'):
                corpus.a500.verify('probe',log,path,1,[])
            row = corpus.a500.verify('probe',log,path,1,[],variable_pal=True)
            self.assertEqual(row['line_delta'],-1)
            bad = log.replace('1248 1','1247 2')
            with self.assertRaisesRegex(ValueError,'refresh'):
                corpus.a500.verify('probe',bad,path,1,[],variable_pal=True)

    def test_changed_frame_is_rejected_on_resume(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            Image.new('RGB',(20,20)).save(root/'test.png')
            with self.assertRaisesRegex(ValueError,'changed capture'):
                corpus.analyse(SimpleNamespace(out=root),{}, {},
                               dict(path='test.png',frame='stale'))

    def test_pot_field(self):
        im = Image.new('RGB',(100,100),'lime')
        im.paste('red',(0,0,18,100))
        self.assertEqual(corpus.pot_field(im),'green')
        im.paste('red',(0,0,50,100))
        with self.assertRaises(ValueError):
            corpus.pot_field(im)
        im.paste('red',(0,0,100,100))
        self.assertEqual(corpus.pot_field(im),'red')

    def test_level_five_ruler(self):
        im = Image.new('RGB',(800,600))
        for x in range(120,680,32):
            im.paste('white',(x,130,x+16,132))
        for i in range(17):
            y = 150+16*i
            im.paste('white',(392,y,440,y+2))
        self.assertEqual(corpus.basicint_positions(im),[72.0]*17)
        im.paste('black',(392,150,440,152))
        with self.assertRaises(ValueError):
            corpus.basicint_positions(im)

    def test_audio_irq_gaps(self):
        im = Image.new('RGB',(800,600))
        with self.assertRaises(ValueError):
            corpus.audio_bursts(im)
        im.paste('cyan',(230,150,270,152))
        im.paste('white',(350,170,380,175))
        im.paste('cyan',(450,177,480,181))
        self.assertEqual(corpus.audio_bursts(im),['short','long'])
