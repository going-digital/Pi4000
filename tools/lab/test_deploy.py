#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the real receiver and controller against an in-memory FAT32 fixture."""
import ctypes as ct
from pathlib import Path
import secrets
import hmac
import sys
import subprocess
import tempfile
from nacl.signing import SigningKey
from controller import Controller, HEADER, CONTROL
from deploy import upload, UPLOAD, envelope

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as tmp:
    lib = Path(tmp)/'deploy.so'
    subprocess.run(['cc','-shared','-fPIC','-O2','-DCM5_DEPLOY','-DCM5_MANAGED_LAB',
                    '-Imachine/arm','tests/cm5_deploy.c','machine/arm/lab.c',
                    'machine/arm/bm_crypto.c','machine/arm/ext/monocypher/monocypher.c',
                    'machine/arm/ext/monocypher/monocypher-ed25519.c','-o',lib],cwd=root,check=True)
    a = ct.CDLL(str(lib))
    a.setup()
    out = ct.create_string_buffer(1082)
    key = secrets.token_bytes(32)
    signer = SigningKey.generate()
    a.deploy_init(bytes(signer.verify_key),key)
    a.lab_init(key,ct.c_uint64(777),b'fixture')

    def exchange(q):
        n = a.lab_packet(q,len(q),out,0)
        return out.raw[:n]

    class Mock(Controller):
        def request(self,op,x=0,y=0,payload=None):
            self.seq += 1
            header = HEADER.pack(b'P4L1',op,0,777,self.seq,x,y)
            q = self.sign(header+(payload(header) if payload else b''))
            assert not exchange(q[:-1]+bytes([q[-1]^1]))
            reply = exchange(q)
            assert reply and reply==self.sign(reply[:-32])
            count = a.write_count()
            assert exchange(q)==reply and count==a.write_count()
            if reply[5]:
                raise ValueError('rejected')
            if self.stop and count:
                raise InterruptedError
            return True

    c = Mock.__new__(Mock)
    c.key,c.seq,c.stop = key,0,True
    image = bytearray(100001)
    image[56:60]=b'ARM\x64'
    image[100:115]=b'BCM2712/trial/1'
    image=bytes(image)
    # Outer HMAC alone must not authorise a damaged AEAD record.
    try:
        c.request(UPLOAD,1,0,lambda h: bytes(40+172))
        raise AssertionError('invalid encrypted envelope accepted')
    except ValueError:
        assert not a.write_count()
    try:
        upload(c,image,SigningKey.generate())
        raise AssertionError('wrong signer accepted')
    except ValueError:
        assert not a.write_count()
    try:
        upload(c,image,signer)
        raise AssertionError('interruption not reached')
    except InterruptedError:
        assert not a.deploy_valid()
    a.deploy_disconnect()
    c.stop=False
    try:
        c.request(UPLOAD,2,32768,lambda h: envelope(
            h,hmac.digest(key,b'P4/CM5/upload/v1','sha256'),image[32768:33792]))
        raise AssertionError('continued after disconnect')
    except ValueError:
        pass
    upload(c,image,signer)
    assert c.request(CONTROL,3)
    a.corrupt()
    assert not a.deploy_valid()
    print('Signed transfer, bounds, wrong signer, retries, interruption and corruption passed')
    if __name__ == '__main__' and len(sys.argv)>1:
        upload(c,Path(sys.argv[1]).read_bytes(),signer)
        assert a.deploy_valid()
