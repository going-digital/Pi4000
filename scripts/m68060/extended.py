"""Compare the kernel's unaligned big-endian .X transfers to exact rationals."""
import ctypes as c
from fractions import Fraction
import math
import random
import struct
import sys

lib = c.CDLL(sys.argv[1])
lib.convert.restype = c.c_uint64
lib.convert.argtypes = (c.c_uint16, c.c_uint64, c.c_uint)
lib.Load96bit.restype = c.c_uint64
lib.Load96bit.argtypes = (c.c_size_t, c.c_size_t)
lib.Store96bit.restype = None
lib.Store96bit.argtypes = (c.c_uint64, c.c_size_t)
buf = c.create_string_buffer(14)
address = c.addressof(buf) + 1
rng = random.Random(68060)
for bits in [0, 1, 2**52-1, 2**52, 2**63, 0x7fefffffffffffff,
             0x7ff0000000000000, 0xfff8000000000123, 0x7ff0000000000001] + [
                 rng.getrandbits(64) for _ in range(50000)]:
    lib.Store96bit(bits, address)
    assert buf.raw[3:5] == bytes(2)
    assert lib.Load96bit(0, address) == bits, hex(bits)

for e in [-16382, -1076, -1075, -1074, -1023, -1022, -1, 0, 1023, 1024, 16383]:
    for trailing in [0, 1, 1023, 1024, 1025, 3072, 2**63-1] + [
            rng.getrandbits(63) for _ in range(500)]:
        sig = 2**63 + trailing
        exact = Fraction(sig) * Fraction(2)**(e - 63)
        try:
            expected = float(exact)
        except OverflowError:
            expected = math.inf
        for sign in (0, 1):
            struct.pack_into('>HxxQ', buf, 1, (sign << 15) | (e + 16383), sig)
            want = struct.unpack('>Q', struct.pack('>d', -expected if sign else expected))[0]
            assert lib.Load96bit(0, address) == want, (sign, e, hex(sig))
            lower = math.nextafter(expected, 0) if expected > exact else expected
            upper = math.nextafter(expected, math.inf) if expected < exact else expected
            for mode, rounded in enumerate((expected, lower if sign else upper,
                                            upper if sign else lower, lower)):
                signed = -rounded if sign else rounded
                result = lib.convert((sign << 15) | (e + 16383), sig, mode)
                assert result == struct.unpack('>Q', struct.pack('>d', signed))[0], (
                    sign, e, hex(sig), mode, hex(result))
print("Extended transfers passed exact rounding, range and round-trip tests")
