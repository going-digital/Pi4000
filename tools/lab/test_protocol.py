#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the bare-metal packet handler directly, without sockets or a board."""
import ctypes as c
from pathlib import Path
import subprocess
import tempfile
import struct
from controller import HEADER, HELLO, STATUS, FETCH, INPUT, PICTURE, SOUND, REPORT, Controller

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as tmp:
    lib = Path(tmp)/'lab.so'
    subprocess.run(['cc','-O2','-shared','-fPIC','-DCM5_IO_FAN','-DCM5_SCENES','-o',lib,'machine/arm/lab.c',
                    'machine/arm/bm_crypto.c'],cwd=root,check=True)
    agent = c.CDLL(str(lib))
    controller = Controller.__new__(Controller)
    controller.key = bytes(range(32))
    session = 0x123456789abcdef0
    agent.lab_init(controller.key,c.c_uint64(session),b'test')
    output = c.create_string_buffer(1082)

    def packet(op, seq, a=0, b=0, boot=session):
        return controller.sign(HEADER.pack(b'P4L1',op,0,boot,seq,a,b))

    def exchange(data):
        n = agent.lab_packet(data,len(data),output,111)
        result = output.raw[:n]
        if result:
            assert result == controller.sign(result[:-32])
        return result

    events = []

    @c.CFUNCTYPE(None,c.c_uint,c.c_int,c.c_int,c.c_uint)
    def event(*args):
        events.append(args)

    pixels = (c.c_uint32*2)(0x112233,0xabcdef)
    def frame():
        agent.lab_frame(pixels,2,1,42,event)

    assert exchange(packet(HELLO,9,boot=0))[26:-32] == b'test'
    key = packet(INPUT,1,1<<24,33)
    assert not exchange(key[:-1])
    assert not exchange(key+b'x')
    assert not exchange(key[:20]+bytes([key[20]^1])+key[21:])
    assert not exchange(packet(INPUT,1,1<<24,33,0x55))
    assert not exchange(packet(STATUS,2))
    ack = exchange(key)
    frame()
    assert ack and exchange(key)==ack
    frame()
    assert events==[(1,0,0,33)]
    assert exchange(packet(PICTURE,2))[5]==0
    assert not exchange(key)
    assert exchange(packet(FETCH,3,PICTURE))[5]==1
    frame()
    assert exchange(packet(FETCH,4,PICTURE))[26:-32]==bytes.fromhex('112233abcdef')
    assert exchange(packet(FETCH,5,PICTURE,6))[5]==2
    assert exchange(packet(SOUND,6,96001))[5]==2
    assert exchange(packet(SOUND,7,2))[5]==0
    samples = (c.c_int16*4)(-32768,32767,-1,1)
    agent.lab_audio(samples,2,48000)
    assert exchange(packet(FETCH,8,SOUND))[26:-32]==struct.pack('<4h',*samples)
    for value in b'\x02job\nOK\x03':
        agent.lab_report(value)
    report = packet(REPORT,9)
    assert exchange(report)[26:-32]==b'job\nOK'
    assert exchange(report)[26:-32]==b'job\nOK'
    assert exchange(packet(REPORT,10))[5]==1
    print('Session, authentication, retry, ordering, RGB, PCM, input and completion passed')

    # Ordinary builds never accept reset commands, even from a paired Mac.
    from controller import CONTROL
    assert not exchange(packet(CONTROL,11,1))
    from controller import fan_healthy
    agent.lab_tach(0, 5000, 0, 20, 0)
    legacy = exchange(packet(STATUS,11))[26:-32]
    assert len(legacy) == 40
    def status_request(op, a):
        assert op == STATUS and a == 200
        controller.seq += 1
        return 0, 0, exchange(packet(op,controller.seq,a))[26:-32]
    controller.seq = 11
    controller.request = status_request
    stat = controller.stats()
    assert fan_healthy(stat) and stat['fan_drive'] == 0 and stat['fan_duty'] == 20
    agent.lab_tach(0, 5000, 20, 100, 1)
    assert not fan_healthy(controller.stats())
    agent.lab_tach(123, 5000, 20, 0, 0)
    assert fan_healthy(controller.stats())
    controller.request = lambda *args: (0, 0, legacy)
    assert not fan_healthy(controller.stats())
    try:
        controller.display()
    except RuntimeError as error:
        assert 'unavailable' in str(error)
    else:
        raise AssertionError("Legacy status decoded as display data")
    del controller.request
    # Only complete contact sheets can be downloaded. An ordinary capture
    # in flight must not be overwritten by a scene fetch.
    assert exchange(packet(PICTURE,15,205,30001))[5] == 2
    reply = exchange(packet(PICTURE,16,205,2))
    assert HEADER.unpack_from(reply)[-2:] == (45, 0x53434e31)
    assert exchange(packet(PICTURE,17,205))[5] == 2
    assert exchange(packet(PICTURE,18,206,7))[5] == 2
    page = (c.c_uint32*(800*286))()
    for i in range(20):
        page[86*800+114] = (i+1)<<8
        agent.lab_frame(page,800,286,45+15*i,event)
    assert exchange(packet(PICTURE,19))[5] == 0
    assert exchange(packet(PICTURE,20,206,0))[5] == 1
    agent.lab_frame(page,800,286,331,event)
    assert exchange(packet(PICTURE,21,206,0))[5] == 0
    for i in range(20):
        offset = (i//5*60*800 + i%5*160)*3
        reply = exchange(packet(FETCH,22+i,PICTURE,offset))
        assert HEADER.unpack_from(reply)[-2:] == (576000, 800<<16 | 240)
        assert reply[26:29] == bytes([i+1])*3
    agent.lab_frame(page,800,286,45+15*39,event)
    assert exchange(packet(PICTURE,42,206,1))[5] == 1
    print('Scene timing, bounds, tile order and incomplete sheets passed')
    stub = Path(tmp)/'control.c'
    stub.write_text("""
    unsigned calls, contacts;
    void cm5_display_status(unsigned *v) {
        v[0] = v[2] = (1920u<<16) | 1080;
        v[1] = 1; v[3] = 16; v[4] = 3840; v[5] = 250;
    }
    int lab_control(unsigned action) { calls++; return action != 3; }
    void lab_contact(void) { contacts++; }
    """)
    managed = Path(tmp)/'managed.so'
    subprocess.run(['cc','-O2','-shared','-fPIC','-DCM5_MANAGED_LAB','-DBCM2712','-o',managed,
                    'machine/arm/lab.c','machine/arm/bm_crypto.c',stub],cwd=root,check=True)
    agent = c.CDLL(str(managed))
    agent.lab_init(controller.key,c.c_uint64(session),b'trial')
    calls = c.c_uint.in_dll(agent,'calls')
    contacts = c.c_uint.in_dll(agent,'contacts')
    reset = packet(CONTROL,1,1)
    assert not exchange(reset[:-1]+bytes([reset[-1]^1]))
    assert not exchange(packet(CONTROL,1,1,boot=session-1))
    assert exchange(packet(HELLO,0,boot=0))
    assert not contacts.value
    ack = exchange(reset)
    assert ack[5]==0 and exchange(reset)==ack
    assert calls.value==contacts.value==1
    assert exchange(packet(CONTROL,2,2))[5]==0
    assert exchange(packet(CONTROL,3,3))[5]==2
    assert exchange(packet(CONTROL,4,4))[5]==2
    assert exchange(packet(CONTROL,5,1,1))[5]==2
    assert calls.value==3
    print('Managed reset, replay, stale session and trial refusal passed')
    controller.request = lambda op, a: (0, 0, exchange(packet(op,6,a))[26:-32])
    assert controller.display() == dict(firmware=[1920,1080], edid_header=True,
        framebuffer=[1920,1080], depth=16, pitch=3840, frames_copied=250)
    print('CM5 display telemetry and legacy detection passed')
