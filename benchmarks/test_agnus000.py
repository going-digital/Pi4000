# SPDX-License-Identifier: MIT
import unittest

from agnus000 import audit


def event(v,h,op,address='000000',data='0000'):
    return dict(clock=100+2*(v*227+h),vpos=v,hpos=h,op=op,address=address,data=data)


class Audit(unittest.TestCase):
    def setUp(self):
        self.rows = [event(v,h,'D1') for v in range(313) for h in (3,5,7,9)]
        self.rows[1:1] = [event(0,3,'WAIT','010000','0001'),event(0,4,'D2','010000')]

    def test_valid(self):
        self.assertEqual(audit(self.rows)['stalls'],{'refresh':1})

    def test_duplicate(self):
        self.rows.insert(1,event(0,3,'D6'))
        with self.assertRaisesRegex(ValueError,'duplicate'):
            audit(self.rows)

    def test_wrong_blocker(self):
        self.rows[1]['data'] = '0005'
        with self.assertRaisesRegex(ValueError,'unmatched'):
            audit(self.rows)

    def test_retry(self):
        self.rows[2]['address'] = '010002'
        with self.assertRaisesRegex(ValueError,'retry'):
            audit(self.rows)

    def test_missing_refresh(self):
        with self.assertRaisesRegex(ValueError,'incomplete'):
            audit(self.rows[:-1])

    def test_position(self):
        self.rows.append(event(312,17,'D7'))
        with self.assertRaisesRegex(ValueError,'illegal'):
            audit(self.rows)
