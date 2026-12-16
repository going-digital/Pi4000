# What the Explorer and the Finder do when they copy: the size first, then the
# data - and the cases around it. Against smbsrv (run.sh). pip install smbprotocol
import sys, os, time, hashlib, smbclient
from smbprotocol.exceptions import SMBException
H=r"\\10.77.0.2\amiga\adf"
smbclient.ClientConfig(username="user", password="amiga")
smbclient.register_session("10.77.0.2", username="user", password="amiga", connection_timeout=30)
fails=0
def rd(name):
    with smbclient.open_file(H+"\\"+name, mode="rb", buffering=0) as f:
        out=b""
        while True:
            b=f.read(65536)
            if not b: break
            out+=b
        return out
def check(name, exp):
    global fails
    got=rd(name)
    ok = got==exp
    if not ok:
        fails+=1
        d=next((i for i in range(min(len(got),len(exp))) if got[i]!=exp[i]), None)
        print("  FAIL", name, "len", len(got), "exp", len(exp), "first diff", d)
    else: print("  ok  ", name, len(got))
def pat(n, s): 
    return (hashlib.sha256(bytes([s])).digest()*(n//32+1))[:n]
big=int(sys.argv[1]) if len(sys.argv)>1 else 5000000
t=time.time()
# garbage on the card first: a file of 0xAA, deleted again
with smbclient.open_file(H+r"\junk.bin", mode="wb", buffering=0) as f:
    for i in range(0, 12*1024*1024, 65536): f.write(b"\xaa"*65536)
smbclient.remove(H+r"\junk.bin")
print("junk %.1fs"%(time.time()-t)); t=time.time()
# A: as the Explorer copies: size first, then the data in order
d=pat(big,1)
with smbclient.open_file(H+r"\a.bin", mode="wb", buffering=0) as f:
    f.truncate(big)
    print("  set size %.2fs"%(time.time()-t))
    for i in range(0,big,65536): f.seek(i); f.write(d[i:i+65536])
print("A %.1fs"%(time.time()-t)); check("a.bin", d); t=time.time()
# B: size 3 MB, only the middle MB written
d=pat(1<<20,2)
with smbclient.open_file(H+r"\b.bin", mode="wb", buffering=0) as f:
    f.truncate(3<<20); f.seek(1<<20)
    for i in range(0,1<<20,65536): f.write(d[i:i+65536])
check("b.bin", bytes(1<<20)+d+bytes(1<<20))
# C: size first, pieces in reverse order
d=pat(2000000,3)
with smbclient.open_file(H+r"\c.bin", mode="wb", buffering=0) as f:
    f.truncate(len(d))
    for i in reversed(range(0,len(d),65536)): f.seek(i); f.write(d[i:i+65536])
check("c.bin", d)
# D: size 5 MB, 2 MB written, cut to 1 MB, then grown to 1.5 MB
d=pat(2<<20,4)
with smbclient.open_file(H+r"\d.bin", mode="wb", buffering=0) as f:
    f.truncate(5<<20)
    for i in range(0,len(d),65536): f.seek(i); f.write(d[i:i+65536])
    f.truncate(1<<20); f.truncate(3<<19)
check("d.bin", d[:1<<20]+bytes(1<<19))
# E: size only, nothing written
with smbclient.open_file(H+r"\e.bin", mode="wb", buffering=0) as f: f.truncate(1500000)
check("e.bin", bytes(1500000))
# F: size, a little written, read through the same handle past what was written
d=pat(100000,5)
with smbclient.open_file(H+r"\f.bin", mode="w+b", buffering=0) as f:
    f.truncate(1<<20); f.seek(0); f.write(d[:65536]); f.write(d[65536:])
    f.seek(50000); x=f.read(65536)
    if x!=d[50000:100000]+bytes(15536): fails+=1; print("  FAIL f read through the handle")
check("f.bin", d+bytes((1<<20)-100000))
# G: overwrite an existing file smaller, no size set (plain put)
d=pat(700001,6)
with smbclient.open_file(H+r"\a.bin", mode="wb", buffering=0) as f:
    for i in range(0,len(d),65536): f.write(d[i:i+65536])
check("a.bin", d)
# H: append to it past the end with a gap
with smbclient.open_file(H+r"\a.bin", mode="r+b", buffering=0) as f:
    f.seek(900000); f.write(b"END")
check("a.bin", d+bytes(900000-700001)+b"END")
print("FAILS", fails)
